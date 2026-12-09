#pragma once

#include "combat_config.h"
#include "combat_resolve.h"
#include "content_reload.h"
#include "creature_activity.h"
#include "holiday_schedule.h"
#include "leveling.h"
#include "npc.h"
#include "pending_entries.h"
#include "persistence.h"
#include "player_statistics.h"
#include "herb_spawner.h"
#include "recipe_catalog.h"
#include "rock_spawner.h"
#include "server_services.h"
#include "tile_index.h"
#include "world_config.h"

#include "chat_commands/chat_command_manager.h"

#include "scripts/hooks.h"
#include "scripts/script_host.h"
#include "scripts/script_settings.h"
#include "scripts/script_state.h"
#include "scripts/script_strings.h"
#include "scripts/script_text.h"

#include "shared/db/database.h"
#include "shared/game/account_bans.h"
#include "shared/game/caster_gear.h"
#include "shared/game/damage.h"
#include "shared/game/direction.h"
#include "shared/game/item.h"
#include "shared/game/item_requirements.h"
#include "shared/game/player.h"
#include "shared/game/profession.h"
#include "shared/game/relationship.h"
#include "shared/game/shop.h"
#include "shared/game/spawn.h"
#include "shared/game/spell.h"
#include "shared/game/swing_mastery.h"
#include "shared/net/cache_service.h"
#include "shared/net/connection.h"
#include "shared/net/protocol.h"
#include "shared/net/tcp_socket.h"
#include "shared/net/timing.h"
#include "shared/util/claude_testing.h"
#include "shared/util/rng.h"
#include "shared/util/unix_time.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace hb::server
{

	// Durable id range for ground items (own range so it never collides with player ids - which count up
	// from 1 - or creature ucids at creature_ucid_base). The ground_instance_id doubles as the wire id.
	inline constexpr std::uint32_t ground_item_id_base = 0x30000000;

	// Ground-field ids (ground_fields.md 3): fields and cells each get a range apart from everything above;
	// neither is persisted, since a field outlives no restart.
	inline constexpr std::uint32_t ground_field_id_base = 0x40000000;
	inline constexpr std::uint32_t ground_field_cell_id_base = 0x50000000;

	// Upper bound of Confuse Language's per-line jumble seed (legacy world 0101): the range of a nonce, not a
	// tunable - the spell's balance lives in its duration and status columns.
	inline constexpr int chat_jumble_seed_max = 1'000'000;

	// Summon and resurrection numbers live in worldserver.json combat.spells (spell_tuning), moved there on
	// 2026-09-08 as balance tunables; max_field_cells stays a constant because it bounds the wire.

	// One rolled strike of a multi-strike outcome (spells.md 4.48). It carries its ROLL index, not its list
	// position: an off-map strike is dropped, and the stagger belongs to the roll, so the hole must stay.
	struct strike_point
	{
		hb::shared::game::tile_coord tile;
		int roll_index = 0; // 0-based, in roll order; NOT the index into the surviving list
	};

	// One rolled impact of an impact_line cast (HB-0883): the tile its shard lands on and when, in landing order.
	struct impact_point
	{
		hb::shared::game::tile_coord tile;
		int offset_ms = 0;    // from the resolve; the beat and every application of this impact share it
		bool in_zone = false; // one of the 4 zone picks, not a corridor step (the record only)
	};

	// What a collected footprint tile carries besides its position, filled in lockstep with the tile list.
	// Decided where the tile is pushed and never re-derived: overlapping squares make the origin unrecoverable.
	struct tile_source
	{
		// WHICH STRIKE THREW IT, as the 0-based ROLL index. 0 on every single-strike outcome, which is the
		// honest reading rather than a placeholder: an outcome that throws nothing separable threw one thing.
		int strike_index = 0;
		// The impact tile pays the roll in full, a splash tile splash_damage_pct of it. Defaults to direct, so a
		// collector that forgets to say keeps the pre-splash behaviour rather than halving a spell.
		bool direct = true;
	};

	// The world server: a fixed-rate tick loop over the login link, enter-game preloads and the live
	// simulation. The tick architecture itself is still deferred (.claude/design/decisions.md).
	class world_runtime
	{
	public:
		// HB-0568: extra chat commands a host adds beside register_all, applied by the constructor's command load.
		// register_commands adds classes after register_all; amend_catalog edits the hb_world rows before they are
		// linked: rows of its own, and parameter choices (hb_world keeps none). Empty in the game.
		struct chat_command_extension
		{
			std::function<void(chat_commands::chat_command_manager&)> register_commands;
			std::function<void(std::vector<hb::shared::game::chat_command_def>&)> amend_catalog;
		};

		// `world` is read here, for the world-enter cache; the runtime keeps no database handle (db_off_tick P4).
		world_runtime(hb::shared::db::database& world, map_service& maps, creature_service& creatures,
		              item_service& items, dialogue_service& dialogue, shop_service& shops,
		              spell_service& spells, spell_shop_service& spell_shops, sky_service& sky,
		              persistence_worker& persistence, persistence_worker& cache_reader, const world_config& config,
		              std::uint16_t interserver_port, std::uint16_t game_port, std::string bind_address,
		              chat_command_extension extension = {},
		              scripts::absent_reference_policy absent_references = scripts::absent_reference_policy::fault);
		// Drains both database workers while this runtime is whole: a completion holds `this`, so none may run
		// after it is gone (risk R5). run() drains first on every normal path; this covers a throw out of run().
		~world_runtime();

		world_runtime(const world_runtime&) = delete;
		world_runtime& operator=(const world_runtime&) = delete;

		// Runs until run_seconds elapses (0 = forever): 0 on a clean exit, 1 if a listener could not open. `player`
		// and `gamedata` are read by the boot steps only; from the loop on, every database call is a persistence job.
		[[nodiscard]] int run(hb::shared::db::database& player, hb::shared::db::database& gamedata,
		                      double run_seconds);
		// Asks run() to leave its loop at the next pass, as a run_seconds expiry does; safe from any thread.
		void request_stop()
		{
			m_stop_requested.store(true, std::memory_order_relaxed);
		}

		// Swaps in a reloaded worldserver.json between two ticks: every tunable the runtime reads, the sky's and the
		// chat log's live keys. Things that hold a stamp of their own (a drop, a countdown) keep it.
		void apply_config(const world_config& config);
		// The rules the client mirrors, as world_rules carries them (HB-0311).
		[[nodiscard]] hb::shared::net::world_rules current_rules() const;
		// The watcher the loop asks every config_reloader::poll_interval_seconds; null (the default) = no reload.
		void set_config_reloader(config_reloader* reloader)
		{
			m_config_reloader = reloader;
		}

		// The script files (HB-0395): every registered script's settings in `scripts_dir` read (written when missing),
		// and its state from `scripts_dir`/metadata, before run() spawns anything. A runtime never opened keeps no files.
		// memory_only (the offline demo): no metadata folder is read, created or written - state lives in memory and
		// is lost at exit, and no settings file is written: a missing one runs on the code defaults in memory.
		enum class script_state_mode : std::uint8_t
		{
			persisted,
			memory_only,
		};
		void open_script_files(const std::filesystem::path& scripts_dir,
		                       script_state_mode state_mode = script_state_mode::persisted);

		// The fingerprint each catalog was loaded at (app.cpp hashes before it loads). A group left unset is
		// reloaded by the first cache check (HB-0253).
		// The assets root (the config's assets_dir): request_content_reload reads new data migrations under it.
		void set_assets_dir(const std::filesystem::path& assets_dir)
		{
			m_assets_dir = assets_dir;
		}
		// HB-0751: reads <assets>/data/holidays.json (a missing file is logged and means no holidays) and sets the
		// active holiday for today; app.cpp calls it once at boot, before run().
		void load_holiday_schedule(const std::filesystem::path& file);
		// HB-0815: <assets>/data/herb_ground.json, the tile ids the herb spawner counts as grass. A missing or bad file
		// is logged once and the grass groups get no tiles. Read before run() bakes the herb pools.
		void load_herb_ground(const std::filesystem::path& file);
		// HB-0794: the player statistics' folder; run() then sweeps the files of characters that no longer exist.
		void open_player_statistics(const std::filesystem::path& directory) { m_statistics.open(directory); }
		// The holiday the world wears now: every world_enter_response carries it and holiday_changed announces a change.
		[[nodiscard]] hb::shared::game::holiday active_holiday() const;
		// For the /holiday command: force a holiday over the schedule, or nullopt to return to it. Re-evaluates at once
		// and sends holiday_changed to every entered session when the active holiday moved.
		void set_forced_holiday(std::optional<hb::shared::game::holiday> forced);
		[[nodiscard]] bool holiday_forced() const;
		// HB-0582: the DEV test spawns file every content reload re-reads; only app.cpp sets it, on a DEV build.
		void set_test_spawns_file(const test_spawns_file& file)
		{
			m_test_spawns_file = file;
		}
		// HB-0477: applies any new hb_world / hb_gamedata data migrations on the cache reader, then runs a cache sweep
		// (trigger "manual"). issuer names who asked in the log.
		void request_content_reload(std::string_view issuer);
		// /reload (HB-0477): the same, and the caller's chat_command_result is sent once that sweep applies, echoing
		// request_id; a caller gone by then gets nothing.
		void request_content_reload_for(std::int64_t character_id, std::uint16_t command_id, std::uint16_t request_id);
		// HB-0886: /ban, /unban, /baninfo - the database half runs on the persistence writer (in queue order); the
		// caller's chat_command_result follows, echoing request_id, and a ban closes the account's world sessions.
		void request_ban_command(std::int64_t character_id, std::uint16_t command_id, std::uint16_t request_id,
		                         hb::shared::game::ban_command command,
		                         std::optional<hb::shared::game::ban_audit> audit);
		// The completion's half on the tick: answers the caller (if still here) and applies the kick.
		void finish_ban_command(std::uint64_t accept_sequence, std::uint16_t command_id, std::uint16_t request_id,
		                        const hb::shared::game::ban_reply& reply);
		// Whether a /ban of this run still holds the account (the preload and claim refusal).
		[[nodiscard]] bool banned_this_run(std::int64_t account_id) const;

		void set_content_fingerprints(const content_fingerprints& loaded_at)
		{
			m_content_fingerprints = loaded_at;
		}

#ifdef DEF_CLAUDE_TESTING
		// Every world save writes every persisted creature, moved or not: the save's full cost on a quiet world.
		void set_resave_every_creature(bool resave)
		{
			m_resave_every_creature = resave;
		}
		// Measurement only: the activation radius in tiles, in place of the shipped ratio of the view range.
		void set_npc_activation_radius(int tiles)
		{
			m_npc_activation_radius_tiles = tiles;
			m_activation_radius_overridden = true;
		}
#endif

		// Validates the character the preload job read and reserves it, holding the whole character for the
		// claim. now is the current monotonic loop time in seconds.
		[[nodiscard]] hb::shared::net::preload_response handle_preload(
			const hb::shared::net::preload_request& request, double now, stored_character loaded);

		// HB-0479, for the /gm command: an entered character's GM mode, nullopt when it is not in the world.
		[[nodiscard]] std::optional<bool> gm_mode_of(std::int64_t character_id) const;
		// Sets it and tells the character and everyone who sees it (entity_gm_mode_changed); false when the
		// character is not in the world.
		bool set_gm_mode(std::int64_t character_id, bool on);
		// HB-0678, for the /teleport command: an entered character's click-teleport toggle, nullopt when it is not in
		// the world; and the setter, false when the character is not in the world.
		[[nodiscard]] std::optional<bool> gm_teleport_of(std::int64_t character_id) const;
		bool set_gm_teleport(std::int64_t character_id, bool on);
		// HB-0724, for the /god command: an entered character's GM god mode, nullopt when it is not in the world; and
		// the setter, answering the god mode now in force (a Debug bot's own god bit may hold it on) or nullopt when
		// the character is not in the world. Turning it on drops every creature's lock on it.
		[[nodiscard]] std::optional<bool> gm_god_of(std::int64_t character_id) const;
		std::optional<bool> set_gm_god(std::int64_t character_id, bool on);
		// HB-0857, for /abilityready: ends an entered character's special ability cooldown (cause gm_ready); false when
		// it wears no ability item, nullopt when it is not in the world.
		std::optional<bool> gm_ready_special_ability(std::int64_t character_id);

		// --- world controls (HB-0568: the offline demo's commands) ---
		// Each runs the game's own path, so its effects and packets match play. World thread only: call them from a
		// chat command's execute (or between ticks); none is thread-safe. A config reload restores the sky and spawn
		// rate dials to the file's values.

		// The map an entered character stands on; nullopt when it is not in the world.
		[[nodiscard]] std::optional<std::int64_t> map_of_character(std::int64_t character_id) const;
		// A map's weather at `intensity` (0..1) inside `kind`'s band, held for the sky's longest dwell; false for a map
		// the sky does not hold. Its players get it with the next sky push.
		bool set_weather(std::int64_t map_id, sky_service::weather_kind kind, double intensity);
		// HB-0905: the weather level (0..1) the map shows, set now and held for the sky's longest dwell, or read back.
		bool set_weather_level(std::int64_t map_id, double level);
		[[nodiscard]] std::optional<double> weather_level_of(std::int64_t map_id) const;
		// HB-0905, for /snow: the snow depth (0..1) a map shows (a building shows its town's); nullopt for a map with
		// no sky. The setter puts the depth on the sky the map shows, pushed to its players and saved at once.
		[[nodiscard]] std::optional<double> snow_depth_of(std::int64_t map_id) const;
		bool set_snow_depth(std::int64_t map_id, double depth);
		// HB-0905, for /season: the season's state (the date in force, whether a GM set it, what it allows), and the
		// date the season runs on for this server run; nullopt returns it to the real date.
		[[nodiscard]] const snow_season& snow_state() const
		{
			return m_sky.snow();
		}
		void set_season_date(std::optional<std::chrono::year_month_day> date);
		// The world clock to `hour` (0..24, 6 = sunrise, 18 = sunset), pushed to every client.
		void set_time_of_day(double hour);
		// One full day-night cycle in real minutes (> 0); false when refused. Pushed to every client.
		bool set_day_length(double minutes);
		// A paused clock holds the hour (the client holds too); the weather keeps moving.
		void set_clock_paused(bool paused);
		// Fills every spawn and every random spawn rule to its cap now, map limits kept. Returns creatures placed.
		int respawn_all();
		// Up to `count` creatures of `creature_id` on free tiles near the character, as random spawns (never saved,
		// counted against the map's random cap). `with_modifiers` keeps the usual modifier roll; false spawns them
		// plain. Returns creatures placed; 0 for an unknown character or creature.
		int spawn_creature(std::int64_t character_id, int creature_id, int count, bool with_modifiers);
		// HB-0634: /r and /reply - whispers `text` to whoever last whispered the character, through the whisper's
		// own gates and delivery. The result names the recipient, or why nothing was sent.
		[[nodiscard]] chat_commands::chat_command_result reply_whisper(std::int64_t character_id, std::string_view text);
		// A creature template by id (digits) or internal name; nullptr when none matches (HB-0587).
		[[nodiscard]] const creature_template* creature_by_ref(std::string_view text) const;
		// Takes every creature but summons out of the world (their saved rows too); spawns refill on their timers.
		int clear_creatures();
		// HB-0882, for /kill: kills living creatures on the character's map with the character as the killer, through
		// the health funnel (experience, statistics, drops, hooks as for a blow): every one within radius_tiles (>= 1).
		// Summons and invulnerable creatures are never taken. Returns creatures killed; 0 for an unknown character,
		// a radius below 1 or none in reach.
		int kill_creatures_near(std::int64_t character_id, int radius_tiles);
		// HB-0676, for /rocks: logs the map's rock spawner (pool, cap, live, clusters, respawns, cooling tiles) to the
		// console. False when the map has no rock spawner.
		bool report_rocks(std::int64_t map_id) const;
		// A map's internal name as log text and the wire carry it (map_service::label_of).
		[[nodiscard]] std::string_view map_label(std::int64_t map_id) const { return m_maps.label_of(map_id); }
		// A map by id (digits) or internal name, as a map_ref argument names it; nullopt when hb_world has none.
		[[nodiscard]] std::optional<std::int64_t> map_by_ref(std::string_view text) const;
		// The respawn speed in percent of normal (100 = as configured, 200 = twice as fast); false when <= 0.
		// Running countdowns restart at the new rate.
		bool set_spawn_rate(double percent);
		// Tops HP, MP and SP up; false when the character is not in the world or is dead.
		bool heal(std::int64_t character_id);
		// Gold into the purse through the one gold path; returns what was granted (0 when it does not fit).
		std::int64_t give_gold(std::int64_t character_id, std::int64_t amount);
		// Up to `quantity` of an item into the bag (gold goes through give_gold); returns the count granted.
		int give_item(std::int64_t character_id, int item_id, int quantity);
		// --- system mail (HB-0605): the server's own letters, for bag overflow (HB-0536) and later grants ---
		// One item a system letter carries, minted straight into the letter (never through a bag).
		struct mail_grant
		{
			int item_id = 0;
			int quantity = 1;
			std::optional<int> durability; // nullopt = the definition's maximum
			bool soulbound = false;
			std::uint16_t color_id = 0;
		};
		// Told once, on the tick, whether every letter of one send_system_mail call landed (false: one was refused, or
		// the recipient's account could not be read; each logged as an error).
		using mail_delivered_callback = std::function<void(bool)>;
		// A letter from the server to a character, online or not: never refused for capacity, never expires, never
		// counts against the player letters. More than max_mail_attachments attachments, or more gold than one stack
		// holds, go as several letters. Server-authored text is checked like a player's; a fault is logged and the text
		// cut to the byte caps. False (and `delivered` never called) only for a character id of 0.
		bool send_system_mail(std::int64_t recipient_character_id, std::string subject, std::string body,
		                      std::int64_t gold, std::vector<mail_grant> items, mail_delivered_callback delivered = {});
		// HB-0788: a system letter of `gold` (at most one purse) to an ONLINE character, its insert appended to the
		// caller's `unit` so the letter and the caller's rows commit or fail together. The caller then queues the unit
		// through enqueue_mail_unit with the returned letter id (which settles the batch). 0, and nothing appended,
		// when the gold does not fit one letter or is not positive.
		[[nodiscard]] std::int64_t attach_system_gold_letter(write_unit& unit, std::int64_t recipient_character_id,
		                                                     std::string subject, std::string body, std::int64_t gold,
		                                                     mail_delivered_callback delivered = {});
		// --- GM item commands (HB-0593) ---
		// An entered character by name, any case; nullopt when nobody of that name is in the world.
		[[nodiscard]] std::optional<std::int64_t> character_by_name(std::string_view name) const;
		// An item definition by id (digits) or internal name. A name resolves only when exactly one id carries it;
		// more than one sets `ambiguous` and returns nullptr.
		[[nodiscard]] const item_definition* item_by_ref(std::string_view text, bool& ambiguous) const;
		// HB-0840: the item catalog (affixes and stores) for /createitem's checks.
		[[nodiscard]] const item_service& items() const { return m_items; }
		// item_by_ref narrowed to what the character holds (bag, worn or currency): a name several ids share resolves
		// to the one held; several held sets `ambiguous`. nullptr when nothing matches or the character is absent.
		[[nodiscard]] const item_definition* held_item_by_ref(std::int64_t character_id, std::string_view text,
		                                                      bool& ambiguous) const;
		// One owned row a grant or a removal touched: its row id and the units added to it or taken from it.
		struct item_row_change
		{
			std::int64_t row_id = 0;
			std::int64_t quantity = 0;
			std::uint16_t affix_id = 0; // HB-0840: the row's affix (give_affixed_item); 0 = none
			std::uint32_t uiid = 0;     // HB-0898: the row's uiid while it is held; 0 = a stack, or a row gone
		};
		// The quantity each owned row of `item_id` holds, by row id: the before half of a grant's or a removal's diff.
		[[nodiscard]] static std::unordered_map<std::uint64_t, std::int64_t>
		row_quantities(const std::vector<hb::shared::net::inventory_item>& inventory, int item_id);
		// give_item reporting the rows it touched: each minted row, and a held stack topped up (its row id and the
		// units it took). `overfill` lets new rows past the bag's slot limit up to its ceiling (slots_under_ceiling).
		// HB-0885: who issued a GM grant - the GM's character (every whole row's maker) and the command's chat_command_log
		// id (its origin_ref).
		struct gm_issue
		{
			std::optional<std::int64_t> character_id;
			std::optional<std::int64_t> log_id;
		};
		int give_item(std::int64_t character_id, int item_id, int quantity, bool overfill,
		              std::vector<item_row_change>& rows, const gm_issue& issuer = {});
		// HB-0840 /createitem --store / --affix: `quantity` copies of a non-stacking item, one row each, each rolled or
		// placed on its own as `grant` says; the bag limit and `overfill` as give_item. One atomic unit, then a
		// snapshot. Returns the copies granted; each row reports its affix.
		int give_affixed_item(std::int64_t character_id, int item_id, int quantity, bool overfill,
		                      const affix_grant& grant, std::vector<item_row_change>& rows,
		                      const gm_issue& issuer = {});
		// HB-0843: the owned uniqueness group that leaves no room for one more copy of `item_id` (with `affix_id`, 0 =
		// plain) on the character now - what capped a grant; nullopt when none does or the character is not in the world.
		struct unique_limit
		{
			std::string group_name; // unique_groups.internal_name (the cache names it)
			int max_count = 0;
		};
		[[nodiscard]] std::optional<unique_limit> owned_unique_limit(std::int64_t character_id, int item_id,
		                                                             int affix_id) const;
		// Takes up to `quantity` of an item from the character: a currency through spend_currency, clamped to what is
		// held; anything else from bag and worn rows, lowest row id first. One atomic unit, then a snapshot. Returns the
		// count removed; `rows` gets each touched row and the units taken from it.
		int take_item(std::int64_t character_id, int item_id, int quantity, std::vector<item_row_change>& rows);
		// Experience through the game's one award path (levels, heal, points, packets); false when not in the world.
		bool award_experience(std::int64_t character_id, std::uint64_t amount);
		// Back to a fresh character: level 1, no experience, every stat at its base, the creation points unspent,
		// full pools; saved at once. Inventory, gear, spells, position and faction are kept.
		bool reset_character(std::int64_t character_id);
		// GM mode does not stop damage; this does: every harmful health change lands as zero. Not persisted.
		bool set_invulnerable(std::int64_t character_id, bool on);
		[[nodiscard]] std::optional<bool> invulnerable_of(std::int64_t character_id) const;
		// --- GM character commands (HB-0732): self-contained, never the player's learn, level-up or allocation ---
		static constexpr int gm_min_level = 1; // a character's first level
		// What gm_set_level did.
		struct gm_level_outcome
		{
			int level = 0;            // the level set
			bool capped = false;      // the asked level was above the character's ceiling
			bool stats_reset = false; // the held build did not fit the new level: all seven back to the base
		};
		// An entered character to `level` (0 is the caller's to refuse), capped at max_level, or traveler_level_cap
		// for a traveler, with no experience into it. Saved at once; pushes entity_experience and stats_updated.
		// nullopt when not in the world.
		[[nodiscard]] std::optional<gm_level_outcome> gm_set_level(std::int64_t character_id, std::int64_t level);
		// What gm_set_stats did; a refused build changes nothing.
		struct gm_stats_outcome
		{
			bool applied = false;
			std::optional<std::size_t> out_of_range; // the first stat outside [base, stat cap], canonical order
			int spent = 0;        // the points the build allocates past the base
			int earned = 0;       // the points the character's level earns
			int level_needed = 0; // the lowest level whose points cover the build (past max_level when none does)
		};
		// All seven stats in canonical order; the build may not spend more than the level earns. The rest of the
		// earned points are unspent. Saved at once; pushes stats_updated. nullopt when not in the world.
		[[nodiscard]] std::optional<gm_stats_outcome> gm_set_stats(
			std::int64_t character_id, const std::array<std::int64_t, hb::shared::game::primary_stat_count>& stats);
		// HB-0866 /reset: the kind of progress undone.
		enum class gm_reset_kind : std::uint8_t
		{
			stat,       // every stat to the base, every earned point unspent
			mastery,    // every mastery to 0
			profession, // every learned profession unlearned
			level,      // level 1, no experience, the stat reset with the level-1 points
		};
		// What gm_reset did; `points` is the unspent stat points after a stat or level reset.
		struct gm_reset_outcome
		{
			int points = 0;
		};
		// Undoes one kind of progress on an entered character. Saved at once; pushes the packets the kind changes
		// (stats_updated, entity_experience, character_masteries, profession_skills). nullopt when not in the world.
		[[nodiscard]] std::optional<gm_reset_outcome> gm_reset(std::int64_t character_id, gm_reset_kind kind);
		// HB-0903 /setskill: what gm_set_profession_skill did.
		struct gm_profession_outcome
		{
			int skill = 0;        // the skill set
			bool learned = false; // the profession was missing and is learned now
			bool capped = false;  // the asked level was outside the profession's range and was held to it
			std::string internal_name;
		};
		// A profession's id from id digits or an internal name (any case); nullopt when the roster has none.
		[[nodiscard]] std::optional<std::int64_t> profession_id_by_ref(std::string_view text) const;
		// An entered character's profession to `level`, held to 1..skill_max; learns it first when missing, with no
		// trainer, cost or path rule (starters are recorded as a learn does). Progress goes to 0. Saved at once; pushes
		// profession_skills (and the private book on a learn). nullopt when not in the world or the id is unknown.
		[[nodiscard]] std::optional<gm_profession_outcome> gm_set_profession_skill(std::int64_t character_id,
		                                                                           std::int64_t profession_id,
		                                                                           std::int64_t level);
		// HB-0718 /goto: where gm_goto put the character.
		struct gm_goto_outcome
		{
			bool placed = false;   // false: the map is not loaded or has no free tile near its start; nothing moved
			bool fallback = false; // a tile was asked and was not free, so the start point was used
			std::int64_t map_id = 0;
			int x = 0;
			int y = 0;
		};
		// Moves an entered character to a loaded map through perform_warp (map change, map points, save): the asked
		// tile when given and free to stand on, else the map's start point or the nearest free tile. No level or
		// faction gate. nullopt when not in the world.
		[[nodiscard]] std::optional<gm_goto_outcome> gm_goto(std::int64_t character_id, std::int64_t map_id,
		                                                     std::optional<std::pair<int, int>> tile);
		// A spell by id (digits) or internal name; nullptr when the catalog has none.
		[[nodiscard]] const spell_definition* spell_by_ref(std::string_view text) const;
		// Teaches one spell into the book (row, book, spell_learned): learned, already_known, not_available (not
		// learnable), or int_too_low / spirit_too_low, which `force` skips. nullopt when not in the world.
		[[nodiscard]] std::optional<hb::shared::game::spell_learn_result> gm_learn_spell(
			std::int64_t character_id, const spell_definition& spell, bool force);
		// Every learnable spell not yet known whose INT and Spirit the character meets (all of them with `force`),
		// ascending id, one spell_learned each. The count taught; nullopt when not in the world.
		[[nodiscard]] std::optional<int> gm_learn_all_spells(std::int64_t character_id, bool force);
		// Takes a spell from the book (row, book, any armed cast of it, spell_forgotten). False when the book lacks
		// it; nullopt when not in the world.
		[[nodiscard]] std::optional<bool> gm_forget_spell(std::int64_t character_id, int spell_id);
		// Empties the book: every row in one unit, any armed cast of a spell no longer known ends, one spell_forgotten
		// listing them all. The count forgotten; nullopt when not in the world.
		[[nodiscard]] std::optional<int> gm_forget_all_spells(std::int64_t character_id);
#ifdef DEF_CLAUDE_TESTING
		// An entered character whose session is a bot (HB-0723): the only targets a bot-granted command may name.
		[[nodiscard]] bool is_bot_character(std::int64_t character_id) const;
#endif

	private:
		// --- tick / loop timing tunables ---
		static constexpr std::chrono::milliseconds tick_interval{50};        // simulation cadence (~20 TPS)
		static constexpr double tick_interval_seconds = std::chrono::duration<double>(tick_interval).count();
		static constexpr std::chrono::milliseconds network_poll_interval{2}; // IO polled far faster than the sim ticks
		static constexpr int max_accepts_per_tick = 8;           // new game connections accepted per tick
		// A login link must say interserver_hello within the window a whole inter-server request gets.
		static constexpr double peer_hello_deadline_seconds = hb::shared::net::interserver_request_timeout_seconds;
		static constexpr double max_advance_step_seconds = 1.0;  // clamp on one sim step's delta after a stall/break
		static constexpr double world_save_interval_seconds = 240.0; // periodic flush of every live player
		// A tick this far behind its own clock logs a hitch (see decisions/server-tuning.md).
		static constexpr double loop_hitch_warn_seconds = hb::shared::net::loop_hitch_warn_seconds;
		// How often worn durability is queued (db_off_tick P3: a dirty-item snapshot, not a write per hit); a save
		// and a logout queue it too, and a break is queued at once.
		static constexpr double durability_flush_interval_seconds = 5.0;
		// What the persistence worker's log lines call this runtime's write units.
		static constexpr std::string_view unit_boot_population = "boot creature population";
		static constexpr std::string_view unit_creature_save = "world save creatures";
		static constexpr std::string_view unit_creature_map_save = "creature map save";
		static constexpr std::string_view unit_creature_sleep_save = "creature sleep save";
		static constexpr std::string_view unit_creature_respawn = "creature respawn";
		static constexpr std::string_view spawned_creatures_table = "spawned_creatures";
		static constexpr std::string_view unit_creature_reap = "creature reap";
		static constexpr std::string_view unit_ground_despawn = "ground item despawn";
		static constexpr std::string_view unit_ground_conjure = "conjured ground item";
		static constexpr std::string_view unit_creature_drop = "creature drop"; // HB-0875: one kill's drops
		static constexpr std::string_view unit_player_save = "player save";
		static constexpr std::string_view unit_player_stats = "stat allocation";
		static constexpr std::string_view unit_citizenship = "citizenship";
		static constexpr std::string_view unit_path_choice = "path choice";       // HB-0629
		static constexpr std::string_view unit_profession_learn = "profession learn";     // HB-0645: row + gold
		static constexpr std::string_view unit_profession_unlearn = "profession unlearn"; // HB-0645
		static constexpr std::string_view unit_profession_progress = "profession progress"; // HB-0645: gains
		static constexpr std::string_view unit_place_object = "place object";               // HB-0660: row replace
		static constexpr std::string_view unit_placed_object_remove = "placed object remove"; // HB-0660: expiry, Despawn
		static constexpr std::string_view unit_cook = "cook";                               // HB-0661: inputs and output
		static constexpr std::string_view unit_brew = "brew"; // HB-0834: inputs, output and a discovery's recipe row
		static constexpr std::string_view unit_recipe_note = "recipe note";       // HB-0834: recipe row + note spent
		static constexpr std::string_view unit_recipe_starters = "recipe starters"; // HB-0834: world-entry top-up
		static constexpr std::string_view unit_fishing_catch = "fishing catch";             // HB-0715: the fish granted
		static constexpr std::string_view unit_herb_gather = "herb gather";                 // HB-0815: the herb granted
		static constexpr std::string_view unit_starter_items = "starter items";   // HB-0629: the creation set
		static constexpr std::string_view unit_engagement_switch = "engagement switch";
		static constexpr std::string_view unit_inventory_move = "inventory move";
		static constexpr std::string_view unit_equip = "equip";
		static constexpr std::string_view unit_ability_timer = "special ability timer"; // HB-0868: one timer row
		static constexpr std::string_view unit_durability = "durability";
		static constexpr std::string_view unit_item_use = "item use";
		static constexpr std::string_view unit_item_dye = "item dye"; // HB-0597: colour set + dye spent, one unit
		static constexpr std::string_view unit_ammo_spent = "ammo spent";
		static constexpr std::string_view unit_drop = "drop";
		static constexpr std::string_view unit_pickup = "pickup";
		static constexpr std::string_view unit_world_control_grant = "world control grant";
		static constexpr std::string_view unit_level_gold = "level gold"; // HB-0782
		// --- world controls (HB-0568) ---
		static constexpr int world_control_spawn_radius_tiles = 8; // spawn_creature's search around the caller
		// spawn_creature leaves this share of a map's creature limit free, so fixed respawns and random groups still
		// find room after a GM fills the map (HB-0587); a tenth keeps a 100-creature map 10 places for its spawns.
		static constexpr int world_control_spawn_reserve_percent = 10;
		static constexpr int world_control_percent_whole = 100;
		static constexpr double hours_per_day = 24.0;              // set_time_of_day's hour onto the clock's t
		static constexpr double spawn_rate_percent_normal = 100.0; // set_spawn_rate's percent onto the factor
		static constexpr std::string_view unit_item_grant = "item grant";
		static constexpr std::string_view unit_item_remove = "item remove"; // HB-0593 /removeitem
		static constexpr std::string_view unit_shop_buy = "shop buy";
		static constexpr std::string_view unit_shop_sell = "shop sell";
		static constexpr std::string_view unit_shop_buyback = "shop buy-back";
		static constexpr std::string_view unit_shop_repair = "shop repair";
		static constexpr std::string_view unit_spell_learn = "spell learn";
		static constexpr std::string_view unit_affix_cleanup = "affix cleanup"; // HB-0840 F.10
		// --- GM character commands (HB-0732) ---
		static constexpr std::string_view unit_gm_level = "gm level";
		static constexpr std::string_view unit_gm_stats = "gm stats";
		static constexpr std::string_view unit_gm_reset_mastery = "gm reset mastery";
		static constexpr std::string_view unit_gm_reset_profession = "gm reset profession";
		static constexpr std::string_view unit_gm_set_profession = "gm set profession"; // HB-0903
		static constexpr std::string_view unit_gm_spell_learn = "gm spell learn";
		static constexpr std::string_view unit_gm_spell_forget = "gm spell forget";
		static constexpr std::string_view unit_mastery_set = "mastery set";
		static constexpr std::string_view unit_enter_fixup = "world enter fix-up";
		static constexpr std::string_view unit_item_quarantine = "item quarantine"; // HB-0885
		static constexpr std::string_view unit_item_repair = "item repair";         // HB-0885
		static constexpr std::string_view unit_refusal_fix = "refused unit fix";    // HB-0845
		static constexpr std::string_view unit_ground_adoption = "ground item adoption"; // HB-0885
		static constexpr std::string_view unit_uiid_watermark = "item uiid watermark"; // HB-0898
		static constexpr std::string_view job_item_verdict = "item verdict";        // HB-0885
		static constexpr std::string_view unit_ledger_settle = "ledger settle";     // HB-0887
		static constexpr std::string_view unit_ledger_open = "ledger open";         // HB-0887
		static constexpr std::string_view unit_ledger_types = "ledger types";       // HB-0887 (S6)
		static constexpr std::string_view job_ledger_forget = "ledger forget barrier"; // HB-0887
		static constexpr std::string_view job_ledger_stamp = "ledger kept-time barrier"; // HB-0891
		static constexpr std::string_view job_ledger_letter_read = "ledger letter read"; // HB-0887
		static constexpr std::string_view unit_ledger_audit = "ledger audit";            // HB-0889
		static constexpr std::string_view job_ledger_audit_types = "ledger audit types"; // HB-0889
		static constexpr std::string_view job_ledger_audit_type = "ledger audit type";   // HB-0889
		static constexpr std::string_view job_ledger_orphans = "ledger orphan sweep";    // HB-0889
		static constexpr std::string_view job_write_prune = "write serial prune";        // HB-0890
		static constexpr std::string_view job_cache_recheck = "cache recheck";
		static constexpr std::string_view job_preload = "preload read";
		static constexpr std::string_view job_presence_barrier = "presence barrier";
		static constexpr std::string_view job_sky_maps = "sky map check";
		// What a world-save log line names as its cause.
		static constexpr std::string_view save_trigger_periodic = "periodic";
		static constexpr std::string_view save_trigger_shutdown = "shutdown";
		// What a cache sweep log line names as its cause.
		static constexpr std::string_view cache_sweep_trigger_periodic = "periodic";
		static constexpr std::string_view cache_sweep_trigger_manual = "manual"; // request_content_reload (HB-0477)

		// --- movement anti-speedhack budget ---
		static constexpr double min_move_interval_seconds = 0.18; // sustained-rate floor between two accepted steps
		// Token-bucket allowance ahead of real time: banked step floors a bunched arrival (server hitch,
		// network stall) may spend instead of being refused (see decisions/server-tuning.md).
		static constexpr double move_burst_steps = 2.0;

		// --- area of interest / npc activation ---
		static constexpr double hunger_percent_divisor = 100.0; // percent-of-max-hunger -> hunger points
		static constexpr int aoi_radius_tiles = 20;        // entity streaming radius, Chebyshev tiles
		// Streaming radius of ground items, ground fields and teleport tiles. Placed map objects stream per
		// category instead (gameobject_stream_radius_tiles, HB-0340), which also covers every use range.
		static constexpr int object_aoi_radius_tiles = 35;
		// A summon whose summoner stands past twice the streaming radius (or on another map) is dismissed (HB-0412,
		// user, 2026-10-08: "double the render distance as a rule of thumb"); checked once a second, not per tick.
		static constexpr int summon_abandon_factor = 2;
		static constexpr int summon_abandon_radius_tiles = summon_abandon_factor * aoi_radius_tiles;
		static constexpr double summon_abandon_check_interval_seconds = 1.0;
		// A creature wakes at a percent of the view range (creatures.activation_view_percent; 1.5x as seeded, user
		// 2026-09-30), so it is already acting when it comes into view.
		static constexpr int percent_of_whole = 100;
		[[nodiscard]] static constexpr int activation_radius_tiles(int view_percent)
		{
			return aoi_radius_tiles * view_percent / percent_of_whole;
		}
		static constexpr int npc_activation_radius_tiles =
			aoi_radius_tiles * creature_tuning{}.activation_view_percent / percent_of_whole;
		static constexpr double npc_decision_interval_seconds = 0.5;
		// What a leash measures from its anchor.
		enum class leash_measure : std::uint8_t
		{
			creature,            // the creature's own travel from its point of contact (user, 2026-10-01, HB-0273)
			creature_and_target, // a pet leashed to its present summoner: the pet and its target both stay inside
			target,              // a random spawn's tether: only how far its target stands from it (HB-0393)
		};
		static constexpr int npc_wander_goal_attempts = 8;      // tries to find a passable wander tile before idling
		// Nodes a creature's path search may expand toward a goal its map's regions say cannot be reached: enough
		// to find the reachable tile nearest it, a tenth of the full budget (see decisions/server-tuning.md).
		static constexpr int unreachable_goal_node_budget = 2000;
		static constexpr int creature_spawn_tile_attempts = 12; // tries to place a fresh spawn before the anchor
		static constexpr int npc_spawn_search_radius = 4;       // search radius if the anchor rect is blocked
		// 1999's random placement (Game.cpp:26959) tried 31 tiles, then skipped the round.
		static constexpr int random_spawn_tile_attempts = 31;
		// Followers stand beside their leader, one ring further out when the first is full.
		static constexpr int random_follower_reach_tiles = 2;
		// Ring-search radius shared by every player-placement path (world entry, warp, teleport, revive,
		// recall) (see decisions/server-tuning.md).
		static constexpr int tile_recovery_radius_tiles = 30;

		// --- creature wander / respawn / ground-item sweep cadence ---
		static constexpr int beside_post_tiles = 1; // "beside its post" is one of the eight tiles around it
		static constexpr double respawn_check_interval_seconds = 0.5;
		static constexpr double ground_despawn_check_interval_seconds = 1.0;

		// --- inventory panel layout (wire-facing pickup placement) ---
		static constexpr int inventory_center_x = 157; // approx. centre of the client inventory panel, logical px
		static constexpr int inventory_center_y = 125;
		static constexpr int pickup_fan_step = 16;   // spacing of the fan-out grid around the centre
		static constexpr int pickup_fan_columns = 5; // the fan wraps every this many slots
		static constexpr int pickup_fan_rows = 5;    // and starts over after this many rows, so it stays on the chest
		static constexpr auto location_equipped = static_cast<std::uint8_t>(hb::shared::game::item_location::equipped);
		static constexpr auto location_inventory = static_cast<std::uint8_t>(hb::shared::game::item_location::inventory);
		static constexpr double min_step_pause_seconds = 0.05; // floor on a creature's on-tile rest (one server tick)

		// --- melee / attack / stance / facing timing ---
		static constexpr int hand_melee_reach_tiles = 1;
		static constexpr int dash_distance_tiles = 2;
		// HB-0857 (special_items_contracts.md W.8, E.1): a second ability request inside this is dropped; the timers
		// are swept on this cadence, never per tick.
		static constexpr double special_ability_request_floor_ms = 250.0;
		static constexpr double special_ability_sweep_seconds = 1.0;
		// E.3: a half-health strike deals at least the target's current HP over this
		static constexpr int half_health_strike_divisor = 2;
		static constexpr double attack_swing_grace_seconds = 0.15; // absorbs tick quantization + client frame jitter
		// HB-0354: the post-action hold refuses a step only inside (hold - this). Sized to the measured arrival skew
		// between two client packets (dev log 2026-10-05, steady walk: earliest 41 ms ahead of pace, p1 30 ms), so an
		// honest client is never refused; a modified one gains at most this much of the hold.
		static constexpr double move_hold_skew_tolerance_seconds = 0.05;
		static constexpr double player_stop_grace_seconds = 0.15; // delay before entity_stopped; no per-step flicker
		// HB-0424 (user, 2026-10-10): one critical strike per ten levels held at most, one regained per minute online.
		static constexpr int levels_per_critical_strike = 10;
		static constexpr double critical_strike_regen_seconds = 60.0;
		// HB-0447: the two cast timing gates. An honest client sends the arm once its step has landed and the release
		// once its own wind-up ended; both reach the server late or early only by the jitter between two of its
		// packets (the same skew move_hold_skew_tolerance_seconds measured) plus the tick that stamps `now`.
		static constexpr double cast_packet_skew_seconds = 0.05;
		static constexpr double cast_timing_tolerance_seconds = tick_interval_seconds + cast_packet_skew_seconds;
		static constexpr std::uint8_t attack_type_basic = 0; // attack_request.attack_type values
		static constexpr std::uint8_t attack_type_dash = 1;
		static constexpr std::uint8_t attack_type_critical = 2;
		static constexpr std::uint8_t stance_peace = 0; // attack_request.stance: a peace-stance swing is animation-only
		static constexpr double stance_change_min_interval_seconds = 0.25; // floor between stance changes (ours)
		// An explicit stance change outranks an attack's stance latch this long: covers a round trip plus a swing
		// queued before the Tab, so a stale attack never undoes the request (ours).
		static constexpr double stance_request_outranks_latch_seconds = 1.0;
		static constexpr double facing_change_min_interval_seconds = 0.05; // floor between accepted turns (ours)

		// --- combat / durability ---

		// --- spell resolution ---
		static constexpr int max_wire_stacks = 255;   // entity_status_effects.stacks is a u8
		static constexpr double percent_full = 100.0; // magic_protection_pct divisor
		// Magic failure is not built yet, so nothing fizzles. It will roll at the release (the target click), never during
		// the wind-up: INT and, later, the skill value against the chance. The INT term below never subtracts for now.
		static constexpr int spell_mastery_default = 100; // stand-in for the skill value: certain success
		static constexpr int spell_int_roll_floor = 50;
		static constexpr int spell_int_roll_divisor = 2;
		static constexpr int spell_success_min_pct = 5;   // never certain failure
		static constexpr int spell_success_max_pct = 100; // the roll is dice(1, 100)
		static constexpr int outcome_chance_certain_pct = 100; // chance_pct rolls dice(1, 100); 100 always lands
		static constexpr int spell_debug_max_victim_notes = 24;         // diagnostics only: resolution record cap
		static constexpr std::size_t spell_debug_max_strike_notes = 12; // diagnostics only: strike-list cap
		// diagnostics only: the impact-list cap, above a full Blizzard (12 corridor steps + 4 zone picks)
		static constexpr std::size_t spell_debug_max_impact_notes = 24;
		// HB-0883: an impact_line aimed further than this (Chebyshev) never touches its caster; within it, everything can
		static constexpr int impact_caster_safe_aim_tiles = 3;
		static constexpr int impact_zone_picks = 4;     // the zone takes exactly 4 impacts (user, 2026-11-05)
		static constexpr int impact_zone_offset_max = 1; // the 2x2: each axis spans the aim and one neighbour
		static constexpr std::size_t determinate_footprint_tiles = 1; // footprint size the exclusive-ward gate judges
		// How far (Chebyshev tiles) a named target may have drifted and still pull the aim onto its new tile
		// (spells.md 4.56) (see decisions/server-tuning.md).
		static constexpr int spell_target_tolerance_tiles = 1;
		static constexpr std::size_t plus_arm_count = 4; // a corridor step's 1999 plus: W, E, N, S

		// --- spell diagnostics: tile/strike/field hashable keys ---
		static constexpr int tile_key_shift = 16; // pack_tile_key: x in the high half, y in the low
		static constexpr std::uint32_t tile_key_low_mask = 0xffffu;
		static constexpr int strike_key_roll_shift = 32; // pack_strike_key: victim | roll | outcome
		static constexpr int strike_key_outcome_shift = 48;
		static constexpr std::uint64_t strike_key_field_mask = 0xffffu;
		static constexpr int field_hit_key_field_shift = 32; // pack_field_hit_key: victim | field

		// --- chat ---
		static constexpr std::string_view chat_trim_bytes = " \t\r\n\v\f";

		// --- faction-home revive maps (internal map names, resolved to ids once at construction) ---
		static constexpr std::string_view aresden_home_map = hb::shared::game::aresden_home_map_name;
		static constexpr std::string_view elvine_home_map = hb::shared::game::elvine_home_map_name;
		// HB-0767: the Halls of Rebirth a citizen revives in, and the jails an enemy-city death lands in.
		static constexpr std::string_view aresden_revival_map = hb::shared::game::aresden_revival_map_name;
		static constexpr std::string_view elvine_revival_map = hb::shared::game::elvine_revival_map_name;
		static constexpr std::string_view aresden_jail_map = hb::shared::game::aresden_jail_map_name;
		static constexpr std::string_view elvine_jail_map = hb::shared::game::elvine_jail_map_name;
		// How long a jailed player cannot leave the jail: 1999's m_iLockedMapTime = 60 * 3 (Game.cpp:41780).
		static constexpr double jail_lock_seconds = 180.0;
		// User, 2026-10-28: a released prisoner is warped home after a 5 s countdown (shown by jail_status phase 1).
		static constexpr double jail_release_countdown_seconds = 5.0;
		// How often a prisoner standing off their jail map (a GM warp) is sent back.
		static constexpr double jail_return_check_seconds = 5.0;

		// --- world-enter wire scaling ---
		static constexpr double per_mille_unit = 1000.0; // world_rules carries a fraction x1000
		static constexpr double parts_per_million = 1'000'000.0; // and the STR damage per point x1e6 (HB-0873)
		static constexpr int wire_u16_max = std::numeric_limits<std::uint16_t>::max(); // bound of a u16 wire field
		// the milestones the boot logs the leveling curve at for review, before the last level below the cap
		static constexpr std::array leveling_review_levels = {1, 5, 10, 20, 50, 100};
		// every primary stat at its base: what the point reconcile subtracts to find the allocated points
		static constexpr int stat_base_total =
			static_cast<int>(hb::shared::net::character_stat_count) * hb::shared::net::character_stat_base;

		// --- items ---
		static constexpr int unlimited_stack_cap = 1'000'000'000; // max_stack < 0 merges to this, clear of int overflow

		// --- spawns, fields, chat and regen ---
		static constexpr int default_spawn_facing = static_cast<int>(hb::shared::game::direction::south);
		// Per-cell lifetime jitter of a field (1999, Game.cpp:25543), so a wall dies raggedly.
		static constexpr int field_jitter_min_seconds = 1;
		static constexpr int field_jitter_max_seconds = 4;
		// jumble_chat_text draws from this with a tiny LCG (Numerical Recipes' 32-bit), not m_roll, so it stays pure.
		static constexpr std::string_view jumble_alphabet = "abcdefghijklmnopqrstuvwxyz";
		static constexpr std::uint32_t jumble_lcg_multiplier = 1664525U;
		static constexpr std::uint32_t jumble_lcg_increment = 1013904223U;
		static constexpr int jumble_lcg_high_bits_shift = 16; // an LCG's high bits are the good ones
		static constexpr double regen_percent_divisor = 100.0; // a percent (variety, recovery) -> a factor
		static constexpr double regen_interval_floor_seconds = 0.5; // no regen tick ever comes sooner than this

		// --- private helpers only this class's own methods call ---
		[[nodiscard]] static double monotonic_seconds();
		[[nodiscard]] static std::string_view trim_chat_text(std::string_view text);
		[[nodiscard]] static bool known_contains(const std::vector<std::uint32_t>& ids, std::uint32_t id);
		static void queue_entity_moved(hb::shared::net::connection& conn, std::uint32_t id,
		                               const hb::shared::game::entity& subject);
		// HB-0399: one entry into the connection's open entity_motion_bundle (closed by the next other message or
		// the next send, whichever comes first).
		static void queue_motion(hb::shared::net::connection& conn, const hb::shared::net::motion_entry& entry);
		[[nodiscard]] static std::int64_t as_int64(const hb::shared::db::value& column);
		[[nodiscard]] static std::optional<std::int64_t> as_nullable_int64(const hb::shared::db::value& column);
		[[nodiscard]] static hb::shared::db::value nullable_cell(const std::optional<std::int64_t>& stored);
		[[nodiscard]] static std::array<std::uint16_t, hb::shared::net::character_stat_count> to_wire_stats(
			const stat_block& s);

		// --- spell diagnostics: enum -> short name, for log/resolution-record lines only (never the wire) ---
		[[nodiscard]] static std::string_view outcome_kind_name(int kind);
		[[nodiscard]] static std::string_view stat_pool_name(int pool);
		[[nodiscard]] static std::string_view outcome_target_name(int target);
		[[nodiscard]] static std::string_view beat_mode_note(beat_draw_mode mode);
		[[nodiscard]] static std::string strike_list_note(const std::vector<strike_point>& strikes,
		                                                  int strike_step_ms);
		[[nodiscard]] static std::string impact_list_note(const std::vector<impact_point>& impacts);
		[[nodiscard]] static std::string_view attack_permission_name(hb::shared::game::attack_permission permission);

		// --- hashable keys and the wall axis: constexpr, so defined here for every translation unit ---
		// A tile as one hashable key: x in the high half, y in the low.
		[[nodiscard]] static constexpr std::uint32_t pack_tile_key(int tile_x, int tile_y)
		{
			return (static_cast<std::uint32_t>(tile_x) << tile_key_shift) |
			       (static_cast<std::uint32_t>(tile_y) & tile_key_low_mask);
		}
		// One strike per target as a key (max_hits_per_target_per_strike): victim | roll | outcome, each needed.
		[[nodiscard]] static constexpr std::uint64_t pack_strike_key(std::size_t outcome_index, int roll_index,
		                                                             std::uint32_t victim_id)
		{
			return ((static_cast<std::uint64_t>(outcome_index) & strike_key_field_mask) << strike_key_outcome_shift) |
			       ((static_cast<std::uint64_t>(roll_index) & strike_key_field_mask) << strike_key_roll_shift) |
			       static_cast<std::uint64_t>(victim_id);
		}
		// One field per target as a key (ground_fields.md 6c): keyed by field, not cell, so a mid-step entity on
		// two cells is hit once while two different fields both land (6b).
		[[nodiscard]] static constexpr std::uint64_t pack_field_hit_key(std::uint32_t field_id,
		                                                                std::uint32_t victim_id)
		{
			return (static_cast<std::uint64_t>(field_id) << field_hit_key_field_shift) |
			       static_cast<std::uint64_t>(victim_id);
		}
		// Do two field cells want one slot (ground_fields.md 6a)? The key is the field group, never the spell id:
		// fields sharing an effect share a group, or one flame would draw and two would tick (spells.md 4.33).
		[[nodiscard]] static constexpr bool same_field_slot(int group_a, int x_a, int y_a, int group_b, int x_b,
		                                                    int y_b)
		{
			return group_a == group_b && x_a == x_b && y_a == y_b;
		}
		// The perpendicular of a facing, 90 degrees clockwise (y grows down): what lays a wall across the cast,
		// derived rather than transcribed from 1999's table (Game.cpp:19557-19566).
		[[nodiscard]] static constexpr hb::shared::game::tile_delta perpendicular_of(
			hb::shared::game::direction facing)
		{
			const hb::shared::game::tile_delta forward = hb::shared::game::direction_delta(facing);
			return {-forward.dy, forward.dx};
		}

		[[nodiscard]] static bool npc_interaction_allowed(const hb::shared::game::player& player,
		                                                  const hb::shared::game::entity& npc_entity);

		// Walkability oracle for the NPC pathfinder: the client's rule, via map_data::is_passable. Built locally
		// by decide_npc and plan_wander_path only.
		class map_passability final : public hb::shared::game::passability
		{
		public:
			explicit map_passability(const hb::shared::game::map_data& map) : m_map(map) {}

			[[nodiscard]] bool is_walkable(int x, int y) const override { return m_map.is_passable(x, y); }

		private:
			const hb::shared::game::map_data& m_map;
		};

		// A PvP aggression mark, held on the player STRUCK and keyed by the striker: they may strike back, up to a
		// kill, with no brand until it expires. Transient: a relog neither launders nor escapes one.
		struct aggression_mark
		{
			std::uint32_t aggressor_id = 0;
			double expires_at_seconds = 0.0;
		};

		// HB-0563: one friend a player lists, with the presence last sent to that player for them (the per-tick push
		// sends only a change). The name is the friend's own spelling, resolved when listed.
		struct social_friend
		{
			std::int64_t character_id = 0;
			hb::shared::net::friend_presence_entry shown;
		};

		// HB-0563: one character a player ignores.
		struct social_ignore
		{
			std::int64_t character_id = 0;
			std::string name;
		};

		// HB-0563: what a social name lookup found, carried from the writer to the tick as values.
		struct social_lookup_result
		{
			bool read_failed = false;
			std::optional<std::int64_t> target_id; // nullopt = no character has that name
			std::string target_name;               // the character's own spelling
			std::uint8_t target_side = 0;          // game::faction value
		};

		// HB-0605: the recipient of a player or GM letter as the send rules judge it, from its session or a lookup.
		struct mail_recipient
		{
			std::int64_t character_id = 0;
			std::int64_t account_id = 0;
			std::string name;
			std::uint8_t side = 0; // game::faction value
			bool ignores_sender = false;
			std::size_t player_letters = 0; // the letters counted against max_mail_player_letters
		};

		// HB-0605: what a refused send must put back on the sender (its unit was dropped whole).
		struct mail_send_undo
		{
			std::int64_t sender_id = 0;
			std::int64_t sender_account_id = 0;
			std::int64_t recipient_id = 0;
			std::int64_t letter_id = 0;
			std::string recipient_name;
			std::vector<mail_attachment> items; // the bag rows as they left, with their use counts
			std::int64_t refund_gold = 0;       // the postage and the attached gold
			std::vector<std::uint64_t> spent_gold_row_ids; // gold stacks the debit removed (their rows still stand)
			std::optional<hb::shared::game::faction> town; // the treasury the postage's tax went to
			std::int64_t town_gold = 0;                     // the whole gold that tax added
			bool as_gm = false;                             // a GM letter: never counted against the 30
		};

		// HB-0605: what a take moved into the bag, kept until its unit lands; a refusal takes it back out exactly.
		enum class mail_take_kind : std::uint8_t
		{
			gold,  // the letter's gold into the purse
			stack, // a stacking attachment joined (or became) the bag stack; the letter's row was removed
			row,   // a non-stacking attachment's own row moved into the bag
		};
		struct mail_take_undo
		{
			std::int64_t character_id = 0;
			std::int64_t account_id = 0;
			std::int64_t letter_id = 0;
			mail_take_kind kind = mail_take_kind::gold;
			int item_id = 0;
			std::int64_t added = 0;          // gold and stack: the units the bag stack gained
			std::uint64_t unlanded_row_id = 0; // a stack the take minted: its row exists only once the unit lands
			std::int64_t letter_gold = 0;    // gold: the letter's gold before the take
			mail_attachment attachment;      // stack and row: the attachment as the letter held it
		};

		// HB-0605: the letters of one send_system_mail call, so its caller hears once whether all of them landed.
		struct mail_system_batch
		{
			std::int64_t recipient_id = 0;
			std::size_t letters_left = 0;
			bool refused = false;
			mail_delivered_callback delivered;
		};

		// One login server link. Nothing but interserver_hello is handled until its hb_schema hash agreed (P4).
		struct peer_session
		{
			hb::shared::net::connection conn;
			bool verified = false;
			double accepted_at_seconds = 0.0; // the hello deadline counts from here
			// Names the link across a barrier's wait (db_off_tick P3): the answer goes to this id, or nowhere if
			// the link closed meanwhile. Never 0.
			std::uint64_t link_id = 0;
		};

#ifdef DEF_CLAUDE_TESTING
		// HB-0399 measurement: a session's outbound traffic, logged per message key once a report interval, with
		// how many motion messages (entity_moved / entity_stopped / entity_facing_changed) each sim tick queued.
		static constexpr double traffic_report_interval_seconds = 10.0;
		static constexpr std::size_t traffic_motion_buckets = 65; // a tick's motion count; the last bucket is "or more"
		struct traffic_watch
		{
			// the connection's tally at the last report, on the heap like the tally itself
			std::unique_ptr<hb::shared::net::traffic_tally> base = std::make_unique<hb::shared::net::traffic_tally>();
			double base_seconds = 0.0;         // when the base was taken (0 = not yet, the session just entered)
			std::uint64_t motion_seen = 0;     // motion messages the tally held at the last sim tick
			std::uint64_t motion_bytes_seen = 0;
			std::uint64_t motion_bytes_max_tick = 0;
			std::array<std::uint32_t, traffic_motion_buckets> motion_per_tick{};
		};
#endif

		// One game-port connection: a client that has connected and may or may not have claimed
		// its ticket yet. Once entered, the spawned player entity lives here.
		// A player's pet out on the map (HB-0436): summoned by a worn pendant, drawn on its owner's tile. Not an npc:
		// it holds no tile, has no AI and is never a target. object_id 0 = no pet out.
		struct pet_out
		{
			std::uint32_t object_id = 0;
			std::uint8_t pet_id = hb::shared::net::no_pet_id;
			std::uint8_t tier = 0;
		};

		// HB-0770: a player's side of the physical resolve, minus the per-blow attack-type bonus and the swung
		// weapon's mastery (both added at the blow, combat_resolve.h).
		// HB-0840: a worn weapon's poison_on_hit effect, as the hit path reads it (item_affixes_contracts.md E.8, F.9).
		struct worn_poison
		{
			int status_effect_id = 0;
			int chance = 0; // per landed hit, in ten-thousandths (proc_chance)
			int seconds = 0;
			int tick_min = 0;
			int tick_max = 0;
		};

		// The regen pools a recovery affix feeds, in session_combat_profile::recovery_pct order.
		static constexpr std::size_t recovery_hp_index = 0;
		static constexpr std::size_t recovery_mp_index = 1;
		static constexpr std::size_t recovery_sp_index = 2;
		static constexpr std::size_t recovery_pool_count = 3;
		struct session_combat_profile
		{
			int hit_ratio_base = 0;      // base_hit_ratio + the DEX bonus + hit_ratio_bonus effects
			int critical_flat = 0;       // max(flat_min, level / flat_level_divisor)
			int critical_damage_pct = 0; // critical_damage_bonus effects
			defender_profile defender;
			// HB-0840, from worn (unbroken) items, affixes and type effects alike: + flat weapon damage, Agile's haste
			// percent, + max critical strikes, and the weapon's poison on hit
			int weapon_damage_bonus = 0;
			int weapon_dice_sides = 0; // G.6: weapon_damage_dice_sides, + sides on each of the weapon's damage_dice
			int haste_pct = 0;
			int critical_capacity = 0;
			std::optional<worn_poison> poison;
			// HB-0856, from the worn weapon only: flat swing damage by day (39) and at night (40), a percent against
			// one creature category (41; category 0 = none), and the basic-swing reach of the swung melee weapon (42; 0 =
			// none). Combined as the larger of two where two weapons could ever carry one.
			int day_damage_bonus = 0;
			int night_damage_bonus = 0;
			int category_damage_id = 0;
			int category_damage_pct = 0;
			int melee_reach_tiles = 0;
			// HB-0846, from every worn unbroken piece: Mana Converting's summed percent (uncapped; the config cap is
			// applied where it is read) and the recovery percent of each regen pool, indexed by recovery_hp_index, recovery_mp_index and recovery_sp_index
			int damage_to_mana_pct = 0;
			std::array<int, recovery_pool_count> recovery_pct{};
			// HB-0488: the summed element absorb percent of every worn unbroken piece, in game::all_elements order
			// (uncapped; combat.absorb.cap_pct is applied where it is read)
			std::array<int, hb::shared::game::all_elements.size()> element_absorb_pct{};
			// HB-0776: the summed stat-bonus effects of the worn pieces (full_stats_of's gear term)
			hb::shared::game::requirement_stats gear_stats;
		};

		// HB-0844: one item link a session was delivered - the copy and the character who linked it.
		struct chat_link_seen
		{
			std::uint32_t uiid = 0;
			std::int64_t owner_character_id = 0;
		};

		struct client_session
		{
			hb::shared::net::connection conn;
			bool entered = false;
			std::int64_t character_id = 0;
			std::int64_t account_id = 0; // owning account (player_items rows minted on pickup need it)
			std::string name;
			hb::shared::game::player entity;
			double last_move_seconds = 0.0;   // last accepted step (diagnostics, warp settle; NOT the speedhack test)
			// HB-0886: this session's connection_ledger row, written on every flag (disputes); 0 = none
			std::int64_t connection_id = 0;
			// HB-0886: a ban took the account: the session closes at the next client pump
			bool ban_kick = false;
			// HB-0900: another login of the account forced this character out: session_ended, then the same close
			bool forced_logout = false;
			int bow_shots_since_wear = 0;     // HB-0779: shots fired since the bow last wore (combat.durability.bow_shots_per_wear)
			// HB-0782: set while the world enter loads the bag; the level gold owed by then is paid once it has.
			bool defer_level_gold = false;
			std::int64_t level_gold_owed = 0;
			// HB-0790: the earliest m_now_seconds the next traveler_level_cap notice may go to this session (a relog resets it).
			double next_traveler_cap_notice_seconds = 0.0;
			// HB-0794: the statistics session this connection's world entry started (0 = none); its logout ends only that.
			std::uint64_t statistics_session_id = 0;
			// HB-0794: the owner's Statistics tab is open (statistics_request 1); pushes run only while it is. Ended by
			// statistics_request 0 and by leaving the world.
			bool statistics_subscribed = false;
			// A snapshot is owed whatever moved: a subscribe inside the rate limit, or one waiting for the lifetime read.
			bool statistics_owed = false;
			// The view revision the owner last received, and when (monotonic seconds; < 0 = never).
			std::uint64_t statistics_sent_revision = 0;
			double statistics_sent_at = -1.0;
			// Pre-entry watchdog: a FIXED deadline from accept, never refreshed; only enter_request_received
			// retires it.
			double accepted_at_seconds = 0.0;
			std::int64_t map_id = 0; // hb_world maps.id the character is on (move validation against its tiles)
			// Its place in m_clients, which is in accept order: the tie order of a nearest search, and how the
			// tile index finds the session again. Its listing there is written by sync_tile alone.
			std::uint64_t accept_sequence = 0;
			tile_index::slot tile_slot;
			// Set the instant a world_enter_request lands (peeked before the deadline check, so a same-tick request
			// counts); retires the deadline whether or not the enter succeeds. Never reset.
			bool enter_request_received = false;
			// Anti-speedhack budget, a token bucket: the earliest arrival the next step may be accepted at, never
			// further behind real time than move_burst_steps floors (see decisions/server-tuning.md).
			double move_ready_at_seconds = 0.0;
			double settled_at_seconds = 0.0;  // time the player's current step finishes sliding onto its tile;
			                                  // creatures only strike a target that is fully settled (not gliding)
			// The tile this player is stepping off (spells.md 4.4b), read only through step_occupancy.
			int step_from_x = 0;
			int step_from_y = 0;
			// A step was streamed and no entity_stopped sent yet; settle_stopped_players sends it once settled, or a
			// remote stopping mid-journey keeps walking on other screens (1999's DEF_OBJECTSTOP).
			bool moving_streamed = false;
			double flinch_until = 0.0;        // staggered by a hit until this time: moves are rejected while it plays
			// HB-0354: the post-action hold - no step before this (less the skew tolerance); set by a swing, a cast
			// resolving or a cast cancelled, and read only through recovery_refusal.
			double move_hold_until = 0.0;
			// Arrival grace deadline (HB-0151), 0 when none: set on world entry and on a map change, cleared by
			// the player's first input. Read only through arrival_protected.
			double arrival_grace_until = 0.0;
			// HB-0767: held in the jail map until this time (0 = free). The sentence counts down only while online, so
			// the deadline is the clock plus the remaining time; hb_player.character_jail stores the remaining time.
			double jail_locked_until = 0.0;
			std::int64_t jail_map_id = no_map_id; // the jail the sentence is served in (valid while locked)
			bool jail_return_failed = false;      // the off-map return already failed and was logged this sentence
			double jail_release_at = 0.0;         // the sentence is over: warp home at this time (0 = not releasing)
			bool dead = false;                // killed and awaiting a player-triggered revive: immovable, cannot act,
			                                  // and never persisted as a death state (save writes the revived state)
			// Vital pools, computed from stats at enter; HP is authoritative here and mirrored by entity_hp. Harm lowers
			// current_hp only through apply_health_delta, where the god-mode gate (HB-0724) stands.
			int current_hp = 1;
			int max_hp = 1;
			int current_mp = 0;
			int max_mp = 0;
			int current_sp = 0;
			int max_sp = 0;
			int hunger = 0;
			int max_hunger = 0;
			// Fractional debt carried between steps so running's sub-1 SP cost and hunger's sub-1 loss per SP
			// accumulate (see handle_move); each is spent once it crosses 1.
			double run_sp_debt = 0.0;
			double hunger_debt = 0.0;
			stat_block stats;                 // seven stats + authoritative level (feeds vitals, regen dice, caps)
			int unspent_stat_points = 0;      // earned, unallocated points; reconciled at world-enter
			std::uint64_t experience = 0;     // experience INTO the current level (resets on level-up)
			// Per-pool regen clock (HB-0853, never persisted): the due time of the next tick (0 = unseeded) and the
			// fraction of a point carried between ticks. SP pauses after last_run_seconds.
			struct regen_clock
			{
				double due_seconds = 0.0;
				double carry = 0.0;
			};
			regen_clock hp_regen;
			regen_clock mp_regen;
			regen_clock sp_regen;
			double last_regen_visit_seconds = 0.0; // the previous regen_players visit (0 = none): the HP freeze's dt
			// HB-0852: HP regen's countdown is frozen until this time, set by dealing or taking damage.
			double combat_until_seconds = 0.0;
			double combat_from_seconds = 0.0; // when the current fight began (the freeze never reaches back past it)
			// Critical strikes held (HB-0424), at most critical_strike_cap(level); one more each
			// critical_strike_regen_seconds while entered (the clock is per session, never persisted). The sent pair
			// is what the client last got in a vitals_update, so a change of either is pushed once.
			int critical_strikes = 0;
			double next_critical_strike_seconds = 0.0;
			// HB-0519: the last civilian <-> combatant switch, unix seconds; nullopt = never (no cooldown).
			std::optional<std::int64_t> engagement_changed_at;
			// HB-0629: the chosen path (hb_world archetypes.id, always > 0); 0 = not chosen. Set at the confirm, before
			// its write lands, so a second confirm is refused at once.
			std::uint8_t archetype_id = 0;
			// HB-0629: the creation set was granted (characters.starter_items_granted); false grants it at this entry.
			bool starter_items_granted = false;
			// HB-0629: creation or path grant units not yet completed. Items may not leave the character (drop, sell,
			// mail) until it is 0, so a refused grant cannot leave a copy behind. Each grant adds one; its settle,
			// queued behind its unit (landed or refused), takes one.
			int starter_grants_pending = 0;
			int sent_critical_strikes = 0;
			int sent_max_critical_strikes = 0;
			double last_run_seconds = 0.0;
			// the character's enter tile (its respawn point for now)
			int spawn_x = 0;
			int spawn_y = 0;
			double last_attack_seconds = 0.0; // monotonic time of the last melee swing (attack-cooldown floor)
			double last_stance_change_seconds = 0.0; // monotonic time of the last ACCEPTED explicit stance change
			                                         // (stance_change_min_interval_seconds bounds the broadcast)
			bool stance_pending = false;             // a request arrived inside the floor; applied when it expires
			bool pending_combat_stance = false;      // the stance that request asked for (the latest one wins)
			double last_facing_change_seconds = 0.0; // monotonic time of the last ACCEPTED turn in place
			                                         // (facing_change_min_interval_seconds bounds the broadcast)
			// Object ids this connection was told about, centred on the player's own position (anti-maphack).
			std::vector<std::uint32_t> known_ids;
			// Static map-object ids told to this connection, apart from known_ids; changes only as the observer moves.
			std::vector<std::uint32_t> known_object_ids;
			// The subset of known_object_ids last sent as a stump (object_appeared felled=1), HB-0750.
			std::vector<std::uint32_t> known_felled_object_ids;
			// teleport tiles this connection has been told about, as packed (x<<16|y) keys (a parallel
			// interest set, like known_object_ids). Teleport tiles never move; the client renders them.
			std::vector<std::uint32_t> known_teleport_tiles;
			// source teleport tiles whose BLOCKED attempt has already been logged this visit (packed x<<16|y),
			// so a denied teleport logs once, not on every step onto it. Cleared on each warp.
			std::unordered_set<std::uint32_t> logged_blocked_teleports;
			// Set when this player steps onto a teleport tile; the warp waits for teleport_resolve_seconds (the step's
			// slide) and handle_move refuses moves meanwhile. Players only.
			bool teleport_pending = false;
			map_teleport pending_teleport{};
			double teleport_resolve_seconds = 0.0;
			// Owned items loaded from hb_player at entry, held in wire shape so a snapshot is a copy; queued back to
			// player_items as drop/pickup/equip change it.
			std::vector<hb::shared::net::inventory_item> inventory;
			// player_items.usage_count by row id, loaded at entry and counted here, so a use never reads the row
			// (db_off_tick 3c). A row id absent from the map has used 0.
			std::unordered_map<std::uint64_t, int> item_usage_counts;
			// HB-0840: each affixed row's affix id by row id (F.2: the affix alone); the row's wire affix block names it
			// while it is loaded and admits the item (resolve_item_affix). A row id absent from the map has no affix.
			std::unordered_map<std::uint64_t, hb::shared::game::item_affix_roll> item_affixes;
			// Row ids whose durability wore since it was last queued: the dirty-item snapshot flushed on
			// durability_flush_interval_seconds, by save_player and at logout. A break is queued at once.
			std::unordered_set<std::uint64_t> worn_item_row_ids;
			// Row ids whose durability changed (without breaking) since the last tick's flush; flush_durability_sends
			// sends their current values as one item_durability_update (HB-0335).
			std::unordered_set<std::uint64_t> durability_unsent;
			// The character's buy-back pool, loaded at entry; every sale and buy-back changes it here first.
			std::vector<buyback_pool_row> buyback_pool;
			// Rows of the last snapshot refused for passing the wire's bound (0 = it was sent); logged when it changes.
			std::size_t snapshot_rows_refused = 0;
			// ground-item instance ids this connection has been told about (a parallel interest set, like
			// known_object_ids). Driven by the observer's movement AND by drops/pickups/despawns nearby.
			std::vector<std::uint32_t> known_ground_item_ids;
			// Ground-field cell ids told to this connection (ground_fields.md 8). Cleared on a warp, unlike
			// known_ground_item_ids: a stale cell would later report `expired` and play an outro on a map left behind.
			std::vector<std::uint32_t> known_field_cell_ids;
			// Per-KIND use cooldown by game::item_effect (the used row's item_effects.cooldown_ms): items of one kind
			// share the gate, whatever row configures them. In memory
			// only - the one wall-clock millisecond value left after the standards wave (unix_time.h).
			std::unordered_map<int, hb::shared::util::unix_millis> effect_cooldown_until_ms;
			// Live NPC conversation, never persisted: the partner's ucid (0 = none) and the node (0 = offering menu).
			// One at a time; ended by range, combat, a warp, the NPC dying or disconnect.
			std::uint32_t talk_npc_ucid = 0;
			std::uint32_t talk_node_id = 0;
			// The open shop (shop-dialog.md; 0 = none), inside the NPC interaction and cleared whenever it ends, so
			// every shop action is range-guarded like the conversation.
			std::uint32_t shop_id = 0;
			// The open spell shop (magic-shop.md sect. 8; 0 = none), held like shop_id; opening either closes
			// the other.
			std::uint32_t spell_shop_id = 0;
			// HB-0896: the open warehouse's npc_offerings id (0 = none), inside the NPC interaction like shop_id; set
			// while the account's storage load is in flight too, which answers the open when it lands.
			std::uint32_t warehouse_offering_id = 0;
			// HB-0896: the bought stage of this character's Character tab (characters.warehouse_stage; 0 = the base).
			int warehouse_stage = 0;
			// The placed object whose window is open (HB-0326; 0 = none), never persisted. One at a time; ended by
			// range, a warp, death, the player closing it, or another interaction opening.
			std::uint32_t dialog_object_id = 0;
			// HB-0661: the open window is a crafting station's. A station use locks movement like an item-use state;
			// a hit, Cancel, closing, a warp or death ends it. Never persisted.
			bool station_locked = false;
			// HB-0660: when this session last had a placement accepted (monotonic seconds); throttles place requests.
			std::optional<double> last_place_accepted_seconds;
			// The craft in hand at the open station (HB-0661): its recipe, the crafts left (the running one included)
			// and when the running one completes (monotonic seconds). Inputs are consumed only at completion.
			struct cook_job
			{
				std::int64_t recipe_id = 0;
				int remaining = 0;
				int cook_ms = 0;
				double finishes_at_seconds = 0.0;
			};
			std::optional<cook_job> cook;
			// HB-0834: the brew in hand at the alchemy bowl: the bowl it names, the recipe, the brews left (the running
			// one included) and when the running one completes (monotonic seconds). Inputs go only at completion.
			struct brew_job
			{
				std::uint64_t bowl_row_id = 0;
				std::int64_t recipe_id = 0;
				int remaining = 0;
				double finishes_at_seconds = 0.0;
			};
			std::optional<brew_job> brew;
			// HB-0834: the private recipes this character knows (hb_player character_recipes), sorted ascending.
			std::vector<std::int64_t> known_recipe_ids;
			// HB-0834: the probe rate gate - when the last answer went (monotonic seconds) and the latest early probe.
			std::optional<double> brew_probe_answered_seconds;
			std::optional<hb::shared::net::brew_probe_request> brew_probe_waiting;
			// The line in the water (HB-0715): rolled at the cast, stepped on the tick, ended by a strike, a miss or an
			// interrupt. Never persisted; a logout drops it and grants nothing.
			struct fishing_job
			{
				std::uint64_t rod_row_id = 0;
				std::int16_t x = 0; // the bobber's world pixel
				std::int16_t y = 0;
				std::int64_t fish_item_id = 0;   // rolled from the catch table at the cast
				int difficulty = 0;              // 0..100, from the fish's value over the catch table
				int mastery = 0;                 // 0..100, the mastery percent at the cast
				double chance_percent = 0.0;     // the hidden catch chance; each dip is the pull with this chance
				double next_chance_tick_seconds = 0.0;
				double next_dip_seconds = 0.0;
				double forced_pull_seconds = 0.0; // the cast + the wait cap: the dip due then is the pull or the loss, 50/50
				std::uint16_t pull_seq = 0;      // the pull's event_seq; 0 while no pull has come
				std::uint16_t window_ms = 0;
				double pull_sent_seconds = 0.0;
				double strike_deadline_seconds = 0.0; // the pull + its window + the latency allowance
				bool forged_strike_logged = false;    // a never-issued seq warns once per line, then logs at debug
			};
			std::optional<fishing_job> fishing;
			// The newest fishing_state event_seq issued; rises for the whole session (wraps past 65535 to 1).
			std::uint16_t fishing_event_seq = 0;
			// When the last cast was attempted, refused ones too (monotonic seconds): the 0.5 s flood guard. A catch or
			// a loss clears it.
			std::optional<double> last_fishing_cast_seconds;
			// Other players' bobber changes for this viewer, sent as one fishing_bobbers at the tick's end.
			std::vector<hb::shared::net::fishing_bobber_entry> pending_bobbers;
			// HB-0815: the plant being picked: its instance id and map, when the 2 s wait ends (monotonic seconds) and
			// the facing toward it. Never persisted; a logout drops it and grants nothing.
			struct herb_gather_job
			{
				std::uint32_t object_id = 0;
				std::int64_t map_id = 0;
				double finishes_at_seconds = 0.0;
				std::uint8_t direction = 0;
			};
			std::optional<herb_gather_job> herb_gather;
			// Other players' pick-up motions for this viewer, sent as one herb_gather_motions at the tick's end.
			std::vector<hb::shared::net::herb_gather_motion_entry> pending_herb_motions;
			// When each placed object may next be used by this player (monotonic seconds), for types with a
			// cooldown only; in memory, so a relog clears it. An entry is dropped once read past its time.
			std::unordered_map<std::uint32_t, double> object_ready_at_seconds;
			// Chat token bucket (chat_system.md), never persisted: starts full, refills one token per
			// chat.rate_period_seconds up to chat.rate_burst. A zero timestamp means the player has not spoken yet,
			// and the first line fills the bucket.
			double chat_tokens = 0.0;
			double chat_tokens_seconds = 0.0;
			// HB-0593: the chat_value_query bucket, apart from chat's so a dropdown never costs a line. Same rules:
			// the first query starts the bucket full.
			bool value_query_started = false;
			double value_query_tokens = 0.0;
			double value_query_tokens_seconds = 0.0;
			// HB-0562: the whisper_presence_query bucket, apart from chat's (same rules as the value-query bucket).
			bool presence_query_started = false;
			double presence_query_tokens = 0.0;
			double presence_query_tokens_seconds = 0.0;
			// HB-0634: who last whispered this player, for /r and /reply; never persisted. 0 = no one yet.
			std::int64_t last_whisperer_id = 0;
			std::string last_whisperer_name;
			// HB-0844: the item links delivered to this session, newest last, at most chat_links_seen_limit; a lookup
			// of any other uiid is refused not_seen. Never persisted: a relog starts empty.
			std::vector<chat_link_seen> chat_links_seen;
			// HB-0844: the chat_item_lookup_request bucket (same rules as the presence bucket).
			bool item_lookup_started = false;
			double item_lookup_tokens = 0.0;
			double item_lookup_tokens_seconds = 0.0;
			// HB-0478: the role as the world enter read it (hb_player character_roles, validated against hb_world
			// roles) and the account's gate (accounts.is_gm_available). Never re-read on the tick: a database change
			// applies at the next world enter. Read only through effective_role.
			std::uint16_t role_level = 0;
			bool gm_available = false;
			// HB-0562: accounts.name, from the same preload read; the chat log names accounts.
			std::string account_name;
			// --- friends and ignores (HB-0563): loaded by the preload, changed by the social requests ---
			std::vector<social_friend> friends; // a traveler's stays empty
			std::vector<social_ignore> ignores;
			// Who may see this player's level and map, indexed by net::social_visibility_field.
			std::array<hb::shared::net::social_visibility, hb::shared::net::social_visibility_field_count>
				social_visibility{hb::shared::net::social_visibility_default, hb::shared::net::social_visibility_default};
			// The level and map the friend push last saw, so a change marks this player for its listeners.
			int social_seen_level = 0;
			std::int64_t social_seen_map_id = 0;
			// The social request bucket (adds, removes, visibility), same rules as the presence bucket.
			bool social_request_started = false;
			double social_request_tokens = 0.0;
			double social_request_tokens_seconds = 0.0;
			// A visibility change the bucket dropped: the owner's list is re-sent once at the next sim tick, however
			// many were dropped, so the client snaps back to the stored value.
			bool social_list_owed = false;
			// --- mail (HB-0605): read after the enter (begin_mail_load), changed by the mail requests and arrivals ---
			bool mail_loaded = false;
			bool mail_inbox_owed = false; // an inbox request arrived before the load answered
			int mail_load_attempts = 0;
			std::vector<mail_letter_record> mail;          // every letter held, oldest first (sent_at, then id)
			std::vector<mail_letter_record> mail_arrivals; // landed while the load was in flight; merged by id
			std::optional<std::uint16_t> mail_unread_sent; // the last mail_unread sent; nullopt = none yet
			// The send bucket and the other-requests bucket, same rules as the social bucket.
			bool mail_send_started = false;
			double mail_send_tokens = 0.0;
			double mail_send_tokens_seconds = 0.0;
			bool mail_request_started = false;
			double mail_request_tokens = 0.0;
			double mail_request_tokens_seconds = 0.0;
			// HB-0479: GM mode (the gm_tag, world chat to everyone). On at every world enter when the effective role
			// is >= gm_role_level, off until /gm --on or the next enter; never persisted.
			bool gm_mode = false;
#ifdef DEF_CLAUDE_TESTING
			// HB-0723: an MCP-driven testing agent (agent_flags). Announced as gm_mode_bot unless in GM mode; ends with
			// the session, never persisted.
			bool bot = false;
			// HB-0724: agent_flag_god, held only while bot is set. Read only through in_god_mode.
			bool bot_god = false;
#endif
			// HB-0724: /god --on - no harm lands and no creature hunts this GM. Off at every enter, never persisted. Read
			// only through in_god_mode.
			bool gm_god = false;
			// HB-0678: /teleport --on - a middle click moves this GM (gm_teleport_request). Off at every login, never persisted.
			bool gm_teleport = false;
			// HB-0568: set_invulnerable; every harmful health change lands as zero. Never persisted.
			bool invulnerable = false;
			// Who attacked this player recently, and until when (aggression_mark); read when a player kills a player.
			// Expired entries drop as the list is walked, so it holds at most one per current opponent.
			std::vector<aggression_mark> aggressors;

			// --- masteries (HB-0489): one entry per mastery with a row, sorted by id; absent = 0 ---
			std::vector<hb::shared::net::character_mastery_entry> masteries;
			// HB-0490: masteries raised since the last persist (ids), and whether the owner's 0x0205 is owed. Gains
			// only mark these; flush_mastery_sends and take_mastery_progress bundle them.
			std::unordered_set<std::uint8_t> masteries_unsaved;
			bool masteries_unsent = false;

			// --- combat stats (HB-0770) ---
			// The worn gear and stats as the physical resolve reads them, rebuilt by combat_profile_of when stale (an
			// equip, an unequip or break, a mastery move, a stat or level change, a status change, a config reload).
			// mutable: full_stats_of (const) refreshes a stale profile for its gear sum
			mutable session_combat_profile combat_profile;
			mutable bool combat_profile_stale = true;
			bool combat_stats_unsent = false; // a change since the last flush_combat_stats
			// HB-0775: the full stats may have moved, so settle_worn_requirements re-checks what is worn. Set with the
			// profile (invalidate_combat_profile), the one mark every stat, level, gear and status change passes.
			bool requirements_stale = true;
			// What the owner last received (combat_stats 0x023A); flush_combat_stats sends only a change.
			std::optional<hb::shared::net::combat_stats> combat_stats_sent;

			// --- professions (HB-0645): one entry per learned profession, sorted by id; absent = not learned ---
			// step_cost is filled on send. Gains only mark these; flush_profession_sends / take_profession_progress
			// bundle them, as the masteries do.
			std::vector<hb::shared::net::profession_skill_entry> professions;
			std::unordered_set<std::uint16_t> professions_unsaved;
			bool professions_unsent = false;
			// Landed resource strikes this session: every profession_strikes_per_wear-th wears the tool. Never stored.
			int profession_strikes = 0;

			// --- spells (.claude/design/plans/partial/spells.md) ---
			// The book as hb_world spell ids (4.14/4.17: vanished spells' rows deleted, unmet ones kept).
			std::vector<int> known_spells;
			// HB-0643: the spells the worn items grant (grants_spell_while_equipped), apart from the book and never
			// persisted. grants_stale asks settle_spell_grants to rebuild it; set by equip and the unequip funnel.
			std::vector<int> granted_spells;
			bool grants_stale = false;
			// HB-0840 E.6: a worn piece came off, so settle_critical_strikes clamps the pool to the new cap.
			bool critical_strikes_stale = false;
			// --- the special ability (HB-0857, special_items_contracts.md E.1) ---
			// The worn ability item's row, row id and type (0 = none worn) and the row's timing as last read. The clock
			// belongs to the CHARACTER (HB-0868): active until, ready at (monotonic seconds, 0 = not running), restored
			// at entry from hb_gamedata special_ability_timers and kept through every equip, swap and removal. Then
			// whether `ready` was told, and the last request (the 250 ms floor). special_items_stale asks
			// settle_special_items to resolve the worn ability and the Blood penalty again; every worn change sets it.
			int ability_effect_id = 0;
			int ability_kind = 0; // the row's game::item_effect (34-37), read by the combat paths
			std::uint64_t ability_item_row_id = 0;
			int ability_item_id = 0;
			int ability_lifetime_seconds = 0;
			int ability_cooldown_ms = 0;
			double ability_active_until = 0.0;
			double ability_ready_at = 0.0;
			bool ability_ready_announced = false;
			// HB-0869: the special_ability_aura the viewers were last told, so only a change is broadcast
			std::uint8_t ability_aura_sent = 0;
			std::optional<double> ability_last_request;
			// The resolved ability item went to the bag (unequip_item); the settle ends an active window (user, 2026-11-04)
			bool ability_item_came_off = false;
			// The timer was restored from its row; the first resolved item caps it to that effect's lifetime / cooldown
			bool ability_timer_cap_pending = false;
			bool special_items_stale = false;
			// The next settle re-sends the state because of a world entry or a content reload, not an equip (HB-0869):
			// it goes out as cause restored.
			bool ability_state_restored = false;
			// HB-0843: the copies a uniqueness group moved at entry or a reload, told at the next settle (91 bag, 92 mail)
			struct unique_move
			{
				std::uint32_t item_id = 0;
				int group_id = 0;
				hb::shared::net::notice_code code = hb::shared::net::notice_code::unique_unequipped;
			};
			std::vector<unique_move> unique_moved;
			// HB-0863: the Blood penalty max_hp carries now (recompute_max_pools), so a worn change re-cuts it
			int max_hp_penalty_applied_pct = 0;
			// A cast in flight, in two steps (spells.md 4.32): arm starts the wind-up, release aims and fires. The
			// arm never expires (4.35); every way out is cancel_cast, the involuntary ones with cast_interrupted.
			bool cast_armed = false;    // a spell is selected and winding up / waiting for its aim
			bool cast_released = false; // the aim arrived and passed its gates; resolution is scheduled
			int cast_spell_id = 0;
			std::uint32_t cast_target_id = 0;
			int cast_tile_x = 0;
			int cast_tile_y = 0;
			double cast_resolve_seconds = 0.0; // monotonic time the wind-up completes. A release BEFORE this
			                                   // waits for it, so a spell always fires wound up and cast_ms
			                                   // stays as authoritative as spell_cast_begin promised.
			std::uint32_t cast_id = 0;         // ties this cast's resolve + every hit it causes together
			// The safe attack mode the release was made under (spells.md 4.58), copied onto the pending cast; the
			// mode lives on the client. Defaults to safe, so a cast with no release cannot hurt its caster.
			bool cast_safe_attack = true;
			bool cast_force_held = false; // the release's Ctrl bit, carried beside the safe mode (HB-0427)
			// The safe mode and Ctrl bits of the newest attack or release request: the player's current choice as the
			// server last heard it, read by a staff's waiting bolt when it fires (HB-0630).
			std::uint8_t last_attack_modes = hb::shared::net::attack_mode_safe;
			// The mana this cast costs, worked out once at the arm and charged from here at the resolve (HB-0395).
			int cast_mana_cost = 0;
			// Per-spell cooldown: spell id -> earliest monotonic cast time; keyed by spell, unlike the item gate.
			std::unordered_map<int, double> spell_cooldown_until;
			// TIMED states currently on this player. Server-only and NEVER persisted: cleared on logout,
			// matching the original. See active_status.h for why this is not on the shared entity.
			std::vector<active_status> statuses;

			// The pendant pet (HB-0436), never persisted. pet_stale asks settle_pets to reconcile it with what is
			// worn and whether the owner lives; set by equip, the unequip funnel, entry, death and revive.
			pet_out pet;
			bool pet_stale = false;
			// Set with pet_stale by an equip or unequip (HB-0446): a pet settle_pets brings out then arrives as
			// summoned (the client plays the summon); every other arrival is already_present.
			bool pet_summoned = false;

			// A pending resurrection offer (spells.md 4.50 item 8) on the DEAD player: 1999's shape plus an expiry
			// and a caster. A newer offer replaces it, so no cast locks a corpse; a reply with no offer is dropped.
			std::uint32_t resurrect_offer_caster_id = 0;    // 0 = no offer stands
			double resurrect_offer_expires_seconds = 0.0;   // monotonic; past it the offer has lapsed
			std::string resurrect_offer_caster_name;        // for the log and (later) the prompt's line

			// HB-0395: the script host its item instances live in, set as it enters the world (on_map_entered) so the
			// static item points can reach it; null before that, when they build nothing.
			scripts::script_host* item_scripts = nullptr;
			// HB-0796: the locale this session's cache is served in (the ledger's served locale); cache pushes follow it
			std::string cache_locale = std::string(hb::shared::net::cache_default_locale);
#ifdef DEF_CLAUDE_TESTING
			// HB-0399 measurement; LAST, so the positional client_session{...} inits keep their meaning
			traffic_watch traffic;
#endif
		};

		// WHO caused a health change - the kill credit: experience, murder, and who a struck creature turns on.
		// Either member may be empty; the id rides beside the pointer so "struck by someone gone" stays expressible.
		struct health_source
		{
			client_session* player = nullptr; // the attacking player, while their session is live
			std::uint32_t id = 0;             // the causer's object id (0 = nothing caused this)
		};

		// HOW a health change arrived: the health funnel's input, read by the damage hooks (HB-0395).
		enum class damage_delivery : std::uint8_t
		{
			melee,       // a swing, a player's or a creature's
			arrow,       // a bow shot landing
			spell,       // a cast's beat
			field,       // a ground field's tick
			status_tick, // a periodic status's tick
			other,       // a potion, the debug kill: nothing struck
		};
		// What the health funnel did: the harm it let through, overkill in full (0 for a heal or a blow it refused),
		// and whether it killed. The number a caller shows is this one, never its own.
		struct health_outcome
		{
			int damage = 0;
			bool killed = false;
			bool evaded = false; // a leash-pulled creature turned the blow aside (HB-0490: a miss, not a hit)
		};

		// --- script hook fire points (HB-0395 groundwork): one named point per later hook, its cause an input ---
		// How a creature came into the world: what add_npc reports and modifier selection will read.
		enum class spawn_kind : std::uint8_t
		{
			resumed,    // a saved creature placed again at boot
			boot_fresh, // a fresh roll topping a spawn up at boot
			respawn,    // a spawn refilled after a kill
			random,     // one of its map's random spawns
			summon,     // conjured by a spell
			placed,     // put in by hand, as the self-test rigs do; no world path passes it
		};
		// How one inventory row came into a player's possession.
		enum class item_origin : std::uint8_t
		{
			loaded,        // read with the character at world entry
			bought,        // a shop purchase
			bought_back,   // a shop buy-back
			picked_up,     // off the ground: a hand pickup or Possession
			granted,       // made by the game: a spell's create_item
			sale_proceeds, // the gold a sale paid, minted as a new stack
			mailed,        // taken out of a letter (HB-0605), or put back after a refused send
			withdrawn,     // taken out of the warehouse (HB-0896)
		};
		// HB-0885: the identity a whole item arriving in a bag or on the ground carries - its own uiid, kept through a
		// hand-off (HB-0898: the new row takes a fresh row id and the same link), or a fresh one minted with its origin.
		// A stackable takes neither.
		struct item_identity
		{
			item_uiid uiid = item_uiid::none;
			item_creation creation;
			// HB-0887: the character putting a ground pile down (ground_items.placed_by_character_id); nullopt = the game.
			std::optional<std::int64_t> placed_by;
		};
		// How one left it.
		enum class item_departure : std::uint8_t
		{
			consumed, // used up: a potion's last use, the last arrow shot
			spent,    // gold paid out to the last coin
			dropped,
			sold,
			unloaded, // the character left the world holding it
			removed,  // taken by a GM command (HB-0593 /removeitem)
			mailed,   // attached to a letter (HB-0605)
			stored,   // put into the warehouse (HB-0896)
		};
		// Why a worn item went back to the bag.
		enum class unequip_cause : std::uint8_t
		{
			requested,  // the player took it off
			displaced,  // an equip took its slot
			broken,     // its durability reached 0
			load_fixup, // loaded worn but broken, or past a uniqueness group (HB-0843), taken off at entry / a reload
			removed,    // it left the character while worn: dropped, or used up
			requirements_unmet, // HB-0775: the full stats no longer meet it (settle_worn_requirements)
		};
		enum class gold_source : std::uint8_t
		{
			sale,
			pickup,
			granted, // a world control (HB-0568)
		};
		// Why a player entered or left a map.
		enum class map_change_reason : std::uint8_t
		{
			login,
			logout,
			warp,     // every perform_warp to another map: a teleport tile, a revive, a recall
			shutdown, // the world stopped with the player in it
		};
		// The world cadence (world_every_second): once a second, beside the respawn check, never at the 20 Hz tick.
		static constexpr double world_second_interval_seconds = 1.0;
		// A creature unstepped this long slept (one clamped sim step): its mana timer resumes, nothing caught up.
		static constexpr double mana_regen_asleep_gap_seconds = max_advance_step_seconds;

		// The points themselves. Each fires its hooks from wave 2 on; until then only the self-test probe hears
		// it. The item points are static, as grant_item and erase_inventory_item are, so their hooks will reach
		// the item's scripts through the session.
		static void on_item_arrived(client_session& session, const hb::shared::net::inventory_item& item,
		                            item_origin origin);
		static void on_item_departing(client_session& session, const hb::shared::net::inventory_item& item,
		                              item_departure cause);
		static void on_item_unequipped(client_session& session, const hb::shared::net::inventory_item& item,
		                               unequip_cause cause);
		// player_on_gain_gold: what is granted - 0 when a script refused it, the asked amount when a raise would not
		// fit the purse.
		[[nodiscard]] std::int64_t on_gold_gaining(client_session& session, std::int64_t amount, gold_source source);
		void on_creature_rolled(npc& instance, spawn_kind kind);
		void on_creature_spawned(npc& placed, spawn_kind kind, double now);
		void on_map_entered(client_session& session, map_change_reason reason);
		void on_map_left(client_session& session, map_change_reason reason);
		void on_boot_done(double now);
		void on_shutdown();
		void on_world_second(double now);
		// The world cadence's gate, called every sim tick.
		void step_world_second(double now);
		// The clean shutdown's points, before the world save: on_shutdown, then every entered player leaves.
		void announce_shutdown();

		// --- firing the script hooks (HB-0395 wave 3, named by HB-0405; world_runtime_hook_points.cpp) ---
		// ONE VERB, fire_hook<hook>(subject, ...): the subject's type must match the hook's family (a creature, a
		// player's session, a map id, nothing for the world, a held item), so a hook cannot reach another family's
		// tables. THE FAST PATH: each fire asks the host first and builds nothing without a listener, so a creature or
		// a player with no subscriber pays a bit test. build(context) returns the hook struct, its reference fields
		// bound to the caller's locals; it runs only when a subscriber will hear it.
		// A creature hook: that creature's own table (entity script, modifier, behavior script).
		template <typename hook_type, typename build_type>
		scripts::hook_flow fire_hook(const npc& subject, double now, const build_type& build)
		{
			static_assert(hook_type::family == scripts::hook_family::creature, "a creature hook fires at a creature");
			scripts::hook_table* hooks = m_scripts.creature_hooks(subject, hook_type::id);
			if (hooks == nullptr)
			{
				return scripts::hook_flow::continue_chain;
			}
			const scripts::creature_view view(subject, m_creatures.template_of(subject.creature_id));
			const scripts::hook_context context(m_script_bridge, now, view);
			hook_type hook = build(context);
			return hooks->fire(hook);
		}
		// The pieces a player wears, by script key: what a player hook reaches after the world and map tables. Sized by the
		// slots up to back (12): a bow (13) or a full_body (15) only replaces slots it clashes with, and a ring (14)
		// is worn in finger 10 or 11, so 12 still bounds a body.
		static constexpr std::size_t worn_piece_capacity =
			static_cast<std::size_t>(hb::shared::game::equip_position::back);
		struct worn_key_list
		{
			std::array<std::uint64_t, worn_piece_capacity> held{};
			std::size_t count = 0;

			[[nodiscard]] std::span<const std::uint64_t> keys() const { return {held.data(), count}; }
		};
		[[nodiscard]] static worn_key_list worn_keys_of(const client_session& player);
		// HB-0898 (PM decision 7): an item instance's script key. A whole item keys on its uiid, so its table and saved
		// state follow it through a ground or buy-back round trip; a stack keys on its row id, tagged so the two
		// ranges never meet.
		static constexpr std::uint64_t stack_script_key_tag = std::uint64_t{1} << 63;
		[[nodiscard]] static std::uint64_t script_key_of(const hb::shared::net::inventory_item& item)
		{
			return item.uiid != 0 ? std::uint64_t{item.uiid} : (item.id | stack_script_key_tag);
		}
		// A player hook: the world table, the player's map's, then the item tables of what the player wears.
		template <typename hook_type, typename build_type>
		scripts::hook_flow fire_hook(const client_session& player, double now, const build_type& build)
		{
			static_assert(hook_type::family == scripts::hook_family::player, "a player hook fires at a player");
			if (!m_scripts.has_listener<hook_type>())
			{
				return scripts::hook_flow::continue_chain;
			}
			const scripts::hook_context context(m_script_bridge, now);
			hook_type hook = build(context);
			const worn_key_list worn = worn_keys_of(player);
			return m_scripts.fire_player(hook, player.map_id, worn.keys());
		}
		// A map hook: the world table, then the map's.
		template <typename hook_type, typename build_type>
		scripts::hook_flow fire_hook(std::int64_t map_id, double now, const build_type& build)
		{
			static_assert(hook_type::family == scripts::hook_family::map, "a map hook fires at a map id");
			if (!m_scripts.has_listener<hook_type>())
			{
				return scripts::hook_flow::continue_chain;
			}
			const scripts::hook_context context(m_script_bridge, now);
			hook_type hook = build(context);
			return m_scripts.fire_map(hook, map_id);
		}
		// A world hook: the world table alone.
		template <typename hook_type, typename build_type>
		scripts::hook_flow fire_hook(double now, const build_type& build)
		{
			static_assert(hook_type::family == scripts::hook_family::world, "a world hook fires with no subject");
			if (!m_scripts.has_listener<hook_type>())
			{
				return scripts::hook_flow::continue_chain;
			}
			const scripts::hook_context context(m_script_bridge, now);
			hook_type hook = build(context);
			return m_scripts.world_table().fire(hook);
		}
		// An item hook's subject: the instance and the session holding it.
		struct held_item
		{
			const client_session& holder;
			std::uint64_t key = 0; // script_key_of
		};
		// An item hook: the instance's own table, reached through the holder's session (static, as the item points
		// are), stamped with the world's clock.
		template <typename hook_type, typename build_type>
		static scripts::hook_flow fire_hook(const held_item& item, const build_type& build)
		{
			static_assert(hook_type::family == scripts::hook_family::item, "an item hook fires at a held item");
			scripts::script_host* host = item.holder.item_scripts;
			scripts::hook_table* hooks = host != nullptr ? host->item_hooks(item.key, hook_type::id) : nullptr;
			if (hooks == nullptr || host->world() == nullptr)
			{
				return scripts::hook_flow::continue_chain;
			}
			const scripts::hook_context context(*host->world(), host->clock_seconds());
			hook_type hook = build(context);
			return hooks->fire(hook);
		}
		// The game's enums as the hook structs carry them (scripts/hook_enums.h).
		[[nodiscard]] static scripts::spawn_cause spawn_cause_of(spawn_kind kind);
		[[nodiscard]] static scripts::delivery_kind delivery_kind_of(damage_delivery delivery);
		[[nodiscard]] static scripts::unequip_reason unequip_reason_of(unequip_cause cause);
		[[nodiscard]] static scripts::map_change_reason map_change_reason_of(map_change_reason reason);
		[[nodiscard]] static scripts::gold_from gold_from_of(gold_source source);
		[[nodiscard]] static scripts::pool_kind pool_kind_of(hb::shared::game::stat_pool pool);
		// An items reload: every held instance's item script linked again (HB-0395).
		void relink_item_scripts();

		// --- the script framework's view of this world (HB-0395, world_runtime_scripts.cpp) ---
		// script_world over the runtime: the queries a script may ask, its rolls on the host's own generator, and
		// its text forwarded to the host's text sink (dropped while none is installed).
		class script_bridge final : public scripts::script_world
		{
		public:
			explicit script_bridge(world_runtime& world) : m_world(world) {}

			[[nodiscard]] bool roll_percent(int percent) override;
			[[nodiscard]] int roll_between(int low, int high) override;
			[[nodiscard]] std::optional<int> distance_tiles(std::uint32_t from_id, std::uint32_t to_id) const override;
			[[nodiscard]] std::optional<std::uint32_t> weakest_prey(std::uint32_t creature_id,
			                                                        scripts::prey_scope scope) override;
			[[nodiscard]] std::optional<std::uint32_t> nearest_prey(std::uint32_t creature_id,
			                                                        scripts::prey_scope scope) override;
			[[nodiscard]] bool is_player(std::uint32_t object_id) const override;
			[[nodiscard]] bool can_cast(std::uint32_t creature_id, std::int32_t spell_id) const override;
			[[nodiscard]] bool set_status_effect(std::uint32_t target_id, std::string_view status_name, int magnitude,
			                                     int duration_ms, std::uint32_t source_id) override;
			[[nodiscard]] bool set_aura(std::uint32_t target_id, std::string_view aura_name) override;
			bool clear_aura(std::uint32_t target_id, std::string_view aura_name) override;
			bool clear_status_effect(std::uint32_t target_id, std::string_view status_name) override;

		private:
			// The one carrier lookup the status calls share: the player or the creature an id names (neither when it is
			// gone), and whether it is alive.
			struct status_target
			{
				client_session* player = nullptr;
				npc* creature = nullptr;
				bool alive = false;
			};
			[[nodiscard]] status_target status_target_of(std::uint32_t target_id) const;
			// Warns once per aura name that set_aura refused it, so a spawn of a thousand creatures logs one line.
			void refuse_aura(std::string_view aura_name, std::string_view why);
			[[nodiscard]] double now_seconds() const override;
			void set_subtitle(std::uint32_t creature_id, const scripts::script_entry& caller, std::string_view key,
			                  std::optional<scripts::subtitle_colour> colour) override;
			void clear_subtitle(std::uint32_t creature_id, const scripts::script_entry& caller) override;
			void tell_player(std::uint32_t player_id, const scripts::script_entry& caller,
			                 std::string_view key) override;
			void tell_everyone(const scripts::script_entry& caller, std::string_view key) override;

			world_runtime& m_world;
			std::unordered_set<std::string> m_refused_auras;
		};
		// The tile an entity with this object id stands on and its map, a player or a live creature; nullopt for
		// neither.
		struct entity_place
		{
			std::int64_t map_id = 0;
			hb::shared::game::tile_coord tile;
		};
		[[nodiscard]] std::optional<entity_place> place_of(std::uint32_t object_id) const;

		// A live item on a world tile (hb_gamedata ground_items); only the top of a tile's z stack renders or is taken.
		// Ownership is a CHARACTER id (standards wave, 2026-09-16), set with owner_protect_until or not at all.
		struct ground_item
		{
			std::uint32_t instance_id = 0; // ground_instance_id (durable + wire id)
			int item_id = 0;               // hb_world items(id)
			int display_id = 0;            // resolved from the item definition (the wire icon)
			std::string item_name;         // internal name, resolved from the definition (the Alt label / future cache)
			std::int64_t map_id = 0;       // hb_world maps.id (ground_items.map_id)
			int x = 0;
			int y = 0;
			int z = 0;
			int quantity = 1;
			// the dropped instance's wear, restored on pickup; nullopt (NULL) = never initialised, enters at full
			std::optional<int> current_durability;
			std::optional<std::int64_t> owner_character_id;                   // characters(id); nullopt = free
			std::uint16_t color_id = 0; // HB-0603: the dropped copy's dye (ground_items.color_id); 0 = the type's own
			// HB-0840: the dropped copy's affix (ground_items.affix_id), restored on pickup; nullopt = none
			std::optional<hb::shared::game::item_affix_roll> affix;
			item_uiid uiid = item_uiid::none; // HB-0885/0898: a whole copy's uiid (its link); none = a stackable
			// HB-0887: who put it down (ground_items.placed_by_character_id); nullopt = the game, or a deleted character
			std::optional<std::int64_t> placed_by_character_id;
			hb::shared::util::unix_seconds dropped_at{};                       // floored
			hb::shared::util::unix_seconds despawn_at{};                       // dropped + lifetime, ceiled
			std::optional<hb::shared::util::unix_seconds> owner_protect_until; // dropped + owner window, ceiled;
			                                                                  // set exactly when there is an owner
		};

		// A fresh drop's three instants from one clock reading: dropped_at floors, both deadlines ceil, and an
		// unowned drop has no protect deadline. Pure and static for self_test_ground_item_windows.
		struct ground_item_windows
		{
			hb::shared::util::unix_seconds dropped_at{};
			hb::shared::util::unix_seconds despawn_at{};
			std::optional<hb::shared::util::unix_seconds> owner_protect_until;
		};
		[[nodiscard]] static ground_item_windows ground_windows_for(hb::shared::util::unix_millis now,
		                                                            std::chrono::milliseconds lifetime,
		                                                            std::chrono::milliseconds owner_protect,
		                                                            bool owned);
		// Load-time clamp: pulls a resumed item's deadlines back to at most now plus the configured window (a
		// shrunk config or a clock moved back). Returns whether anything moved; pure for the self-test.
		[[nodiscard]] static bool clamp_ground_windows(ground_item& item, hb::shared::util::unix_millis now,
		                                               std::chrono::milliseconds lifetime,
		                                               std::chrono::milliseconds owner_protect);
		// What the world tells the login server about a character: an entered session wins over a reservation.
		// Pure and static for self_test_character_presence.
		[[nodiscard]] static hb::shared::net::character_presence presence_verdict(bool entered_session,
		                                                                          bool pending_reservation);

		// A placed ground field (ground_fields.md 3), one per placing cast: snapshots and a copied payload, so it
		// outlives its caster's logout like a status tick does - do not make it follow pending_cast.
		struct ground_field
		{
			std::uint32_t field_id = 0;
			// Presentation and credit only: rides ground_field_appeared; the field never needs the caster to exist.
			std::uint32_t caster_id = 0;
			// The caster across a relog: a field burns its own caster and a relog mints a new object id, so the rule
			// keys on the character id. 0 matches nobody.
			std::int64_t caster_character_id = 0;
			std::uint32_t cast_id = 0; // the cast that placed it: a status the field lands names it (4.74)
			std::int64_t map_id = 0;   // NEVER re-read from the caster's session, which may warp
			int spell_id = 0;
			std::string spell_name;    // internal name, for the log line
			int element = 0;           // hb::shared::game::damage_element, stamped onto every spell_hit
			// What every tick carries (legacy world 0112; spells.md 4.73b): the placing spell's closure, snapshotted -
			// `element` is a lossy projection and spell_id can move on a reseed, so neither rebuilds it.
			hb::shared::game::aspect_set aspects = hb::shared::game::magic_pass_aspects();
			int field_group = 0;       // the (map, tile, field_group) "one per tile" key
			double tick_interval = 0.0; // seconds, from the placement row's tick_ms
			stat_block caster_stats;                              // snapshot: the field's power was set at placement
			hb::shared::game::combatant_identity caster_identity; // snapshot: see the struct comment
			// Snapshot of the release's safe attack mode (spells.md 4.58): decides who ELSE the field may strike; it no
			// longer reaches the caster (see apply_field_cell_tick).
			bool safe_attack = true;
			bool force_held = false;    // snapshot of the release's Ctrl bit (HB-0427)
			bool offensive = false;     // snapshot of spell.category == offensive
			// can_target_self is deliberately not snapshotted: a field applies to whoever stands on the tile.
			bool can_target_friendly = false;
			// The outcome set applied at each cell each tick, copied at placement so a content edit cannot retarget a
			// field already burning (as pending_cast copies its spell).
			std::vector<spell_outcome_def> payload;
		};

		// One tile of a field, with its own id because the wire is per cell (ground_fields.md 8). Every clock here
		// is monotonic loop time: a field never touches a database.
		struct ground_field_cell
		{
			std::uint32_t cell_id = 0;
			std::uint32_t field_id = 0;
			int x = 0;
			int y = 0;
			double placed_at = 0.0;   // drives age_ms on the wire: 0 age = play the intro
			// Per-cell lifetime with 1999's 1-4 s jitter (Game.cpp:25543), so a wall dies raggedly, not on one frame.
			double expires_at = 0.0;
			double next_tick_at = 0.0; // each cell fires on its OWN clock, seeded one interval after placement
		};

		// --- the spell beat schedule (.claude/design/plans/partial/spells.md 4.4a / 4.4b) ---
		// Who a beat finds on its tile, and how much: a mover occupies both tiles, the two shares summing to 1.
		struct tile_occupancy
		{
			client_session* player = nullptr; // exactly one of these two is set
			npc* creature = nullptr;
			double share = 0.0; // 0 < share <= 1; a magnitude is paid out times this
		};

		// A BOW SHOT IN FLIGHT (HB-0375): rolled at the click, landed by resolve_pending_arrows when the arrow would
		// arrive. Ids only, since the shooter or the target may be gone by then.
		struct pending_arrow
		{
			std::uint32_t attacker_id = 0;
			std::uint32_t target_id = 0;
			std::int64_t map_id = 0;      // the map it was shot on: a target that left it is missed
			std::uint8_t attack_type = 0; // echoed on ranged_impact (basic or critical)
			int raw_damage = 0;           // after the shooter's output scale; armour and wards apply at impact
			int mastery_id = 0;           // the bow's items.mastery_id, trained at impact (HB-0490)
			std::uint8_t shooter_facing = 0; // HB-0770: the facing at the shot; the target's at impact decides "behind"
			double impact_at_seconds = 0.0;
		};

		// The bolt a battle staff's swing chose (HB-0630), carried by its pending swing and paid when it fires.
		struct pending_bolt
		{
			std::uint64_t staff_row_id = 0; // the swung staff: another weapon, or this one broken, fires nothing
			int spell_id = 0;
			int mana_cost = 0;            // priced at the choice, paid at the fire
		};
		// A MELEE SWING WAITING FOR ITS IMPACT (HB-0637), a player's or a creature's: accepted and animated at the
		// request, harm applied at resolve_at_seconds, cancelled by a flinch, a death, a step or a warp. Ids only, since
		// either side may be gone by then; one per attacker, keyed by the attacker's entity id.
		struct pending_swing
		{
			std::uint32_t target_id = 0;
			std::uint8_t attack_type = 0;     // echoed on the resolution (after the no-critical-held downgrade)
			std::uint8_t rolled_type = 0;     // the type the player's damage rolls as (a staff critical rolls basic)
			bool harmless = false;            // peace stance or a no-damage zone at the request: animation only
			bool adds_critical_bonus = true;  // a creature's critical adds the flat bonus (HB-0413)
			int reach_tiles = 0;              // the swing's reach: a target that left it is not struck
			std::uint64_t weapon_row_id = 0;    // the player's swung melee weapon (0 = bare hand): another one misses
			double output_scale = 1.0;        // the player's output factor at the request (Berserk, a set's bonus)
			std::optional<pending_bolt> bolt; // HB-0630: this swing chose the bolt (0 melee damage)
			bool resource_strike = false;     // HB-0645: a strike at a resource node; weapon_row_id holds the tool
			double resolve_at_seconds = 0.0;
		};

		// ONE OUTCOME LANDING ON ONE TILE, waiting for its beat. A cast's footprint is decomposed into these at
		// resolve time and they then fire one at a time, each against whoever is on its tile WHEN IT LANDS.
		struct scheduled_application
		{
			std::size_t outcome_index = 0; // into pending_cast::spell.outcomes
			int tile_x = 0;
			int tile_y = 0;
			int offset_ms = 0; // from the resolve. 0 for every application of a retarget_each_tick=0 spell.
			// The strike that threw this, as its 0-based roll index (spells.md 4.48): the scope of the per-strike hit
			// cap. A non-multi-strike outcome is one strike, index 0.
			int strike_index = 0;
			// Whether this tile is the outcome's impact, decided by the collector and carried unchanged. True is the
			// pre-splash behaviour; only the `damage` kind reads it.
			bool direct = true;
		};

		// Who cast a spell (HB-0395): a player's cast answers to the release's rules, a creature's to its target rule.
		enum class caster_kind : std::uint8_t
		{
			player,
			creature,
		};
		// Who a creature's cast may harm (plan creature_scripting sect. 1, user 2026-10-07): what the caster would
		// attack, or every damageable entity in the footprint (an explosion). Invulnerable keepers never.
		enum class cast_target_rule : std::uint8_t
		{
			faction,
			everyone,
		};
		// THE CASTER AS THE SPELL CORE READS IT, taken once at the resolve, so the core needs no session and a creature
		// casts through it too. A creature's stats stay blank: its outcomes roll at their base.
		struct cast_caster
		{
			std::uint32_t id = 0;
			std::int64_t map_id = 0;
			hb::shared::game::tile_coord tile;
			std::uint8_t facing = 0;
			stat_block stats;
			double magic_damage_factor = hb::shared::game::magic_damage_factor_normal;
			hb::shared::game::combatant_identity identity;
			bool safe_attack = true;
			bool force_held = false; // the release's Ctrl bit (HB-0427)
			caster_kind kind = caster_kind::player;
			cast_target_rule target_rule = cast_target_rule::faction; // read for a creature's cast only
		};

		// A cast resolved but still landing. Self-contained: no session or catalog pointer, since either can die
		// within its beats; the caster is looked up fresh and the spell is a copy taken at resolve.
		struct pending_cast
		{
			std::uint32_t cast_id = 0;
			std::uint32_t caster_id = 0;
			// A player's cast is abandoned when its caster leaves; a creature's lands whatever befalls its caster,
			// so a death blast outlives the body (HB-0395).
			caster_kind kind = caster_kind::player;
			cast_target_rule target_rule = cast_target_rule::faction; // read for a creature's cast only
			std::int64_t map_id = 0; // the map the cast landed on - NEVER re-read from the session, which may warp
			spell_definition spell;
			stat_block caster_stats;                              // snapshot: the cast's power was set when it fired
			// Snapshot of the worn magic damage bonuses and penalties (HB-0388), for the damage outcomes alone - direct
			// and splash, never a field or a status tick, as 1999's caster bonus reached only the spot-damage paths.
			double caster_magic_damage_factor = hb::shared::game::magic_damage_factor_normal;
			hb::shared::game::combatant_identity caster_identity; // snapshot: a brand earned by an early beat
			                                                      // must not change who a later beat may strike
			// Snapshot of the release's safe attack mode (spells.md 4.58): one cast is judged under one set of rules.
			bool safe_attack = true;
			bool force_held = false; // the release's Ctrl bit, snapshotted with it (HB-0427)
			int aim_x = 0;
			int aim_y = 0;
			// HB-0883: aimed past impact_caster_safe_aim_tiles, so no impact_line row touches the caster this cast
			bool impact_spares_caster = false;
			double started_at = 0.0; // monotonic time of the resolve; every offset_ms is measured from it
			std::vector<scheduled_application> applications; // sorted by offset_ms, STABLE so ties keep ordinal order
			std::size_t next = 0;                            // how many have fired
			bool abandoned = false;                          // the caster went away mid-schedule
			bool affected_target = false; // an outcome reached a victim (HB-0490: the Magic gain's +2 against +1)
			// Damage applications per target for the whole cast (user, 2026-09-07: only `damage` charges it). Never
			// cleared, so the per-tick and total caps read alike until tick_count > 1 means something (flagged).
			std::unordered_map<std::uint32_t, int> hits_this_tick;
			// Damage applications per (outcome, strike, target), keyed by pack_strike_key: a strike spreads across the
			// schedule, so a per-beat counter would reset mid-count.
			std::unordered_map<std::uint64_t, int> hits_this_strike;
			// the resolution record, accumulated across the beats and emitted as ONE line when the last lands
			std::string schedule_note;
			std::string victim_notes;
			int victim_notes_kept = 0;
			int victim_notes_dropped = 0;
			// Diagnostic only: `anchored` stood in the footprint at resolve, `found` was hit by some beat; the
			// difference shows who walked in and who walked out (4.4a).
			std::unordered_set<std::uint32_t> anchored;
			std::unordered_set<std::uint32_t> found;
			// One "Immune" per victim per cast (user, 2026-09-08): the first refusal speaks and later ones are dropped,
			// so a damage+rider cast does not say it twice. A field tick announces nothing at all.
			std::unordered_set<std::uint32_t> announced_immune;
			std::unordered_set<std::uint32_t> announced_evaded; // the same once-per-victim rule for an evade
		};

		void accept_peers(double now);
		void service_peers(double now);
		// An unverified link's message: false closes the link (not a hello, malformed, or an hb_schema mismatch).
		[[nodiscard]] bool verify_peer(peer_session& peer, const hb::shared::net::message& received);
		void dispatch_peer(peer_session& peer, const hb::shared::net::message& received);
		// dispatch_peer's cases: each deserializes one inter-server request and drops a malformed one, logged. A
		// preload and an "absent" presence answer wait for a barrier (defer_preload / defer_presence).
		void route_preload_request(peer_session& peer, const hb::shared::net::message& received);
		void route_preload_cancel(const hb::shared::net::message& received);
		void route_presence_request(peer_session& peer, const hb::shared::net::message& received);
		// HB-0900: a forced entry marks the account's entered sessions for logout and drops its reservations; how many
		// sessions were marked.
		std::size_t force_logout_account(std::int64_t account_id);
		// HB-0900: a forced preload whose own checks passed met the account's session: kick it and hold the preload
		// for a second, plain read. True when held (nothing is answered yet).
		[[nodiscard]] bool begin_forced_hold(std::uint64_t link_id, const hb::shared::net::preload_request& request,
		                                     const hb::shared::net::preload_response& answer);
		// HB-0900: forced preloads wait here until the account's sessions have closed (their logout saves queued),
		// then take the normal barrier read; past force_logout_wait_seconds they answer server_error.
		void service_held_preloads(double now);
		enum class held_preload_step : std::uint8_t
		{
			wait,
			release,
			expire,
		};
		[[nodiscard]] static held_preload_step next_held_preload_step(bool account_in_world, double now,
		                                                              double deadline_seconds);
		// The login server's delete guard, answered from memory: is this character entered, or reserved and
		// unclaimed? The account id is logged, not matched. A present answer goes at once; absent waits.
		[[nodiscard]] hb::shared::net::character_presence_response handle_character_presence(
			const hb::shared::net::character_presence_request& request) const;

		// Accepts up to max_accepts_per_tick game connections and stamps each pre-entry deadline from
		// m_now_seconds, one of the few paths that reads the member rather than a `now` parameter.
		void accept_clients();
		// Flushes, drains and dispatches client packets, each request against its own arrival time (tick_now
		// feeds the hitch report only); closes a session past its pre-entry deadline.
		void service_clients(double tick_now);
		// True once `now` is timeout_seconds past accept with no world_enter_request received; receipt alone
		// retires the deadline. Pure, so it is pinned without a socket.
		[[nodiscard]] static bool pre_entry_timed_out(bool enter_request_received, double accepted_at_seconds,
		                                              double now, double timeout_seconds);
		// ARRIVAL GRACE (HB-0151): until a loading client's first input or the deadline, nothing hunts or harms it.
		// Whether a grace with this deadline still stands. A corpse has none; the deadline itself is outside.
		[[nodiscard]] static bool arrival_grace_active(double grace_until, bool dead, double now);
		// Whether this message is the player acting. The clock probe is the client's own, sent while loading,
		// and a move ends the grace only once the step is accepted (a stale old-map step is refused).
		[[nodiscard]] static bool input_ends_arrival_grace(hb::shared::net::message_id id);
		[[nodiscard]] static bool arrival_protected(const client_session& session, double now);
		// HB-0724: god mode, by /god or a bot's agent_flag_god. No harm lands and no creature hunts the player.
		[[nodiscard]] static bool in_god_mode(const client_session& session);
		// Whether creatures leave this player alone: under arrival grace or in god mode. Every creature's acquire,
		// chase and strike asks it, so they agree.
		[[nodiscard]] static bool shuns_creatures(const client_session& session, double now);
		// HB-0724: every creature locked on this player decides at once; the chase-drop then lets it go.
		void release_creature_locks_on(std::uint32_t player_id, double now);
		void begin_arrival_grace(client_session& session, double now);
		void end_arrival_grace(client_session& session);
		// Claims a preload ticket and spawns the character, re-checking the tile for occupancy at claim time and
		// landing on the nearest free one (server_error only if none is within tile_recovery_radius_tiles).
		[[nodiscard]] hb::shared::net::world_enter_response handle_world_enter(
			client_session& session, const hb::shared::net::world_enter_request& request);
#ifdef DEF_CLAUDE_TESTING
		// HB-0573: Debug never enforces the build gate; a self-test forces it on to exercise the refusal.
		bool m_test_force_build_gate = false;
#endif
		// A pre-entry session's message: only a well-formed world_enter_request acts, anything else is ignored.
		// Returns false for a refused enter (its reason is queued); the caller drops the session after the flush.
		[[nodiscard]] bool admit_to_world(client_session& session, const hb::shared::net::message& incoming);
		// Everything a newly entered player gets on the enter response's flush: inventory, spell book, sky.
		void send_entry_snapshot(client_session& session);
		// Routes one message from an ENTERED session by id; an unknown id is ignored
		// (see decisions/enter-game-handoff.md).
		void dispatch_entered_message(client_session& session, hb::shared::net::message_id id,
		                              const hb::shared::net::message& incoming, double now);
		// Deserializes one request and hands it to `handler`; a malformed body is dropped without a reply.
		template <typename request_type, void (world_runtime::*handler)(client_session&, const request_type&)>
		void route_request(client_session& session, const hb::shared::net::message& incoming);
		// route_request for a handler that also takes the request's arrival time.
		template <typename request_type,
		          void (world_runtime::*handler)(client_session&, const request_type&, double)>
		void route_timed_request(client_session& session, const hb::shared::net::message& incoming, double now);
		// Answers the client's cache hash-validation (loc_item/effect/map/creature). Stateless, so it is served
		// before OR after world entry.
		void handle_cache_sync(client_session& session, const hb::shared::net::cache_sync_request& request);
		// HB-0796: answers with every resource id + hash served for the locale (chat_commands at this session's hash),
		// and remembers the served locale for the session's cache pushes. Stateless like the sync: before OR after entry.
		void handle_cache_ledger(client_session& session, const hb::shared::net::cache_ledger_request& request);
		// Clock sync + latency probe: replies with the server's unix time, echoing the client's token so the client
		// can match the reply and measure the round-trip.
		void handle_server_time(client_session& session, const hb::shared::net::server_time_request& request);
		// Validates a one-tile step (origin, adjacency, standable, unoccupied, the anti-speedhack budget) and
		// queues a confirm or a snap-back. `now` is when the request arrived.
		void handle_move(client_session& session, const hb::shared::net::move_request& request, double now);
		// HB-0354: starts (or extends) the post-action move hold from `action_end` - a swing's end, a cast's
		// resolve or cancel. Never shortens one already running.
		static void hold_movement_after(client_session& session, double action_end);
		// The recovery refusals in their order: a running stagger first, then the post-action hold (refused only
		// inside hold - move_hold_skew_tolerance_seconds); nullopt when neither holds the step.
		[[nodiscard]] static std::optional<hb::shared::net::move_reject_reason>
		recovery_refusal(const client_session& session, double now);
		// This session's movement floor right now: the base floor stretched by any slowing status. One place,
		// because the budget test, the budget stamp and the revive/resurrect reset must all use the same number.
		[[nodiscard]] double move_floor_of(const client_session& session) const;
		// Charges one step to the anti-speedhack budget and stamps the step clocks, from EVERY path that moves a
		// player a tile (the walk and the critical's dash), so no movement side-steps it.
		static void spend_move_budget(client_session& session, double now, double floor_seconds);

		// --- entity streaming / area of interest ---
		// Two tiles on one map within the interest radius (Chebyshev): the primitive every visibility test uses.
		[[nodiscard]] bool within_interest(std::int64_t map_a, int ax, int ay, std::int64_t map_b, int bx,
		                                   int by) const;
		// True when any OTHER entity (player session or npc) on map_id stands on (x, y); exclude_id is the
		// mover's own object id so it never blocks itself.
		[[nodiscard]] bool tile_occupied(std::int64_t map_id, int x, int y, std::uint32_t exclude_id) const;
		// THE TILE INDEX (HB-0266). Called wherever a session's or a creature's tile, map, entered or dead state
		// changes: it lists an entered, living player and a live creature on the tile they stand on, and nothing
		// else - the membership the three scans it replaced tested for.
		void sync_tile(client_session& session);
		void sync_tile(npc& subject);
		// The session accepted with this sequence, by binary search (m_clients is in accept order), or nullptr.
		[[nodiscard]] client_session* find_session_by_sequence(std::uint64_t accept_sequence);
		// Reconciles one observer's interest in a subject (appeared/vanished); returns whether it was already
		// visible, so the caller can add a moved message.
		bool stream_to(client_session& observer, std::uint32_t subject_id, std::int64_t subject_map_id,
		               const hb::shared::game::entity& subject, const std::string& subject_name,
		               hb::shared::net::entity_kind kind, int attack_delay_ms = 0);
		// stream_to's body, for the subject alone; stream_to adds a player subject's pet.
		bool stream_entity_to(client_session& observer, std::uint32_t subject_id, std::int64_t subject_map_id,
		                      const hb::shared::game::entity& subject, const std::string& subject_name,
		                      hb::shared::net::entity_kind kind, int attack_delay_ms);
		// PETS (HB-0436). A pet is seen exactly when its owner is: shown with the owner, hidden with it.
		// The pet the session should have out: its worn pendant's summon_pet row, none while dead or not entered.
		[[nodiscard]] pet_out wanted_pet(const client_session& owner) const;
		// Reconciles every pet_stale session's pet; on the 2 ms poll, so an equip shows its pet without a tick wait.
		void settle_pets();
		void spawn_pet(client_session& owner, const pet_out& wanted, hb::shared::game::pet_arrival arrival);
		// The pet is gone from the world: every observer that knew it is told `removed`.
		void despawn_pet(client_session& owner);
		// The observer is shown the owner's pet (entity_appeared, kind pet) and now knows it.
		void show_pet(client_session& observer, const client_session& owner,
		              hb::shared::game::pet_arrival arrival = hb::shared::game::pet_arrival::already_present);
		// The observer, if it knows this pet, is told it vanished, and why.
		static void hide_pet(client_session& observer, std::uint32_t pet_object_id,
		                     hb::shared::game::entity_vanish_reason reason);
		// After the observer's view of a player changed: its pet follows (shown if the player is known, else hidden).
		void reconcile_pet_view(client_session& observer, std::uint32_t owner_id);
		// A creature's status changed (its death, for a dismissed summon): everyone who knows it is told.
		void broadcast_status(const npc& subject);

		// Invisibility (#32; spells.md 4.50 item 20): hidden from an observer who reads the carrier as an ENEMY.
		// Enforced by never sending the entity, so a modified client has nothing to draw; footsteps are the client's.
		[[nodiscard]] bool concealed_from(const client_session& observer, std::uint32_t subject_id,
		                                  const hb::shared::game::entity& subject) const;
		// The same question for any viewer's identity, so a creature asks it too - a monster that still hit an
		// invisible player would make the spell useless.
		[[nodiscard]] bool concealed_from_viewer(const hb::shared::game::combatant_identity& viewer,
		                                         std::uint32_t viewer_id, std::uint32_t subject_id,
		                                         const hb::shared::game::combatant_identity& subject) const;
		// Who is concealed, kept by refresh_concealment alone, so the streaming hot path tests an empty set
		// rather than walking statuses per observer per step.
		std::unordered_set<std::uint32_t> m_concealed_ids;
		// Recomputes one entity's concealment and, when it changed, re-streams the entity to every player; a
		// no-op otherwise, so it is safe on every status change.
		void refresh_concealment(std::uint32_t object_id, const std::vector<active_status>& statuses);
		// Re-run stream_to for one subject against every entered player. Used by refresh_concealment; the
		// subject is resolved by id (player session or npc), and a subject that is neither is ignored.
		void restream_subject(std::uint32_t subject_id);
		// The one visibility rule for a message about an ENTITY: every session whose known_ids holds it
		// (geometry is for events about a PLACE). include_subject also sends it to the subject's own session.
		void broadcast_to_observers_of(std::uint32_t subject_id, const hb::shared::net::message& packed,
		                               bool include_subject);
		// The same rule for a motion entry (a stop or a turn), observers only: the subject drew its own.
		void broadcast_motion_to_observers_of(const hb::shared::net::motion_entry& entry);
		// After mover stepped: reconcile every other player AND every npc against the mover and vice-versa.
		void broadcast_move(client_session& mover);
		// Returns a player's pose to rest and tells its observers (entity_stopped); the player twin of
		// broadcast_npc_stopped, so a remote does not keep walking.
		void broadcast_player_stopped(client_session& mover);
		// Sends the stop for every player whose last step settled with none after it within
		// player_stop_grace_seconds; runs on the 2 ms poll, since a stop a tick late is a visible extra stride.
		void settle_stopped_players(double now);
		// After an npc stepped: reconcile every player's view of it.
		void broadcast_npc_move(npc& subject);
		// After an npc went idle (path exhausted, last slide finished): tell every observer that knows it to
		// return it to its rest pose, so it leaves the looping walk animation it was streamed into.
		void broadcast_npc_stopped(npc& subject);
		// On entry: stream in everything in range to the newcomer, and the newcomer to everyone in range.
		void announce_enter(client_session& newcomer);
		// A stored skin / hair / underwear id the appearance_colors palette no longer holds is drawn as the lowest id
		// of its usage (HB-0442), with a warning; never a crash, never a 0.
		void settle_appearance_colors(hb::shared::game::appearance& look, std::string_view character_name) const;
		// On exit: send vanished to everyone who currently knows the leaver. `pet_reason` is what its pet's observers
		// are told: removed on a logout (the pet goes with it), left_view on a map change (it travels along).
		void announce_leave(const client_session& leaver, hb::shared::game::entity_vanish_reason pet_reason);
		// Reconciles one observer's static-object interest set against its AOI; objects never move, so only the
		// observer's own movement drives it.
		void stream_objects(client_session& observer);
		// Same reconcile for TELEPORT tiles (the client renders them, e.g. a debug tint). Driven purely by
		// the observer's own movement; teleport tiles never move.
		void stream_teleports(client_session& observer);
#ifdef DEF_CLAUDE_TESTING
		// DEBUG: stream the creature spawn regions on the observer's map (home anchor + spawn rectangle) so a
		// debug client can draw the spawn-tint overlay. Sent once per map on enter/warp; debug builds only.
		void stream_creature_spawns(client_session& observer);
		// HB-0399: once per sim tick, each entered session's motion count for the tick; logs a session's traffic
		// report every traffic_report_interval_seconds.
		void sample_traffic(double now);
		void report_traffic(client_session& session, double now);
#endif

		// --- teleportation ---
		// Whether a player may take this teleport: always true, the one hook for future entry requirements.
		[[nodiscard]] bool teleport_allowed(const client_session& session, const map_teleport& teleport) const;
		// HB-0781: true when the destination map's level cap (maps.max_level) refuses this character; the
		// map_level_cap notice (required_value = cap + 1) is already sent. Same-map warps are never refused.
		[[nodiscard]] bool map_level_refused(client_session& session, std::int64_t dest_map_id);
		// Warps a player onto a teleport destination (the nearest free tile when it is held), re-streams and
		// persists. Returns false, changing nothing, when it cannot resolve or is full; both revives rely on that.
		// `exact` (Teleport, HB-0411) lands on the named tile or aborts instead of sliding to a nearby free one, and keeps
		// the player's facing.
		enum class warp_landing : std::uint8_t
		{
			nearest_free,
			exact,
		};
		// `gm` skips the map level cap (HB-0718: a GM move is never gated); every other gate is already outside this call.
		enum class warp_gate : std::uint8_t
		{
			normal,
			gm,
		};
		bool perform_warp(client_session& session, const map_teleport& teleport,
		                  warp_landing landing = warp_landing::nearest_free, warp_gate gate = warp_gate::normal);
		// Teleport's gate (HB-0411), asked at the release and again at the resolve: is (x, y) within the spell's range, a
		// tile the caster may stand on (passable, not water), free of any living body, and not the caster's own?
		[[nodiscard]] bool destination_open(const client_session& caster, const spell_definition& spell, int x,
		                                    int y) const;
		// The content-free tile rule behind Teleport's gate and the GM click-teleport (HB-0678): (x, y) is not the
		// caster's own tile, is passable, and holds no living body. Reads only map and body data, never a spell.
		[[nodiscard]] bool destination_tile_open(const client_session& caster, int x, int y) const;
		// Completes any teleport whose mover has now finished sliding fully onto the tile (now >= the session's
		// teleport_resolve_seconds): allowed -> warp; rejected -> clear the lock and log once. Players only.
		void resolve_pending_teleports(double now);

		// --- persistence (write-behind since db_off_tick P3: the tick queues units and never waits) ---
		// Queues an entered session's whole saved state as ONE atomic unit; returns the statements queued.
		std::size_t save_player(client_session& session);
		// Queues an entered session's primary stats and unspent points alone (after a stat spend).
		void persist_stats(const client_session& session);
		// The characters-row statement for the stat block, shared by save_player and persist_stats.
		[[nodiscard]] static write_op stats_statement(const client_session& session);
		// Queues every entered session's save (the periodic world save / shutdown flush). Returns the statements.
		[[nodiscard]] std::size_t save_all_players();
		// The whole world save (players, then creatures), timed: one log line per save, a warning past the hitch
		// threshold. `trigger` names why it ran ("periodic", "shutdown").
		void save_world(std::string_view trigger, bool with_creatures);
		// Hands a character's unit to the worker and stamps the character's write serial, which the presence
		// and preload barriers compare against (sect. 4.5). An empty unit is dropped.
		void enqueue_player_unit(std::int64_t character_id, write_unit unit);
		// Appends one absolute durability statement per worn row id still owned, and clears the set.
		static void take_worn_durability(client_session& session, write_unit& unit);
		// The dirty-item snapshot's timer: queues every session's worn durability as its own unit.
		void flush_worn_durability();
		// Seeds the player_items / buyback_history id sequences from MAX + 1 (user decision Q5). False = the world
		// cannot number new rows and must not serve.
		[[nodiscard]] bool seed_row_id_sequences(hb::shared::db::database& player, hb::shared::db::database& gamedata);
		// HB-0898: the uiid sequence above everything issued, its first block reserved (written) and later blocks
		// written through the queue. False refuses the boot.
		[[nodiscard]] bool seed_uiid_sequence(hb::shared::db::database& player);
		// Boot: WARN under 1% of the uiids left, ERROR under 0.1%.
		static constexpr std::uint64_t uiid_warning_divisor = 100;
		static constexpr std::uint64_t uiid_error_divisor = 1000;
		void warn_uiid_headroom() const;
		// Reads what every stored character holds (highest stat, stat total, level): the floor a reload may not
		// lower a cap below. Boot only.
		void seed_held_maxima(hb::shared::db::database& player);
		// HB-0794: the boot sweep - the statistics files of characters not in hb_player.characters go. Boot only.
		void sweep_player_statistics(hb::shared::db::database& player);
		// HB-0794: a player's melee swing or arrow, landed or not, into its statistics.
		void statistics_note_strike(const client_session& attacker, bool landed, bool critical);
		// HB-0794: HP a blow took, into the attacker's dealt and the victim's taken counters. `victim_creature_id` is
		// the creature's type for a creature victim, 0 for a player.
		void statistics_note_harm(const health_source& source, const client_session* victim_player, int victim_creature_id,
		                      int hp_lost, bool self_inflicted);
		// HB-0794: a debit of `amount` of a currency, counted as gold spent when the currency is gold. Beside each
		// apply_gold_debit, which is static and cannot reach the statistics.
		void statistics_note_gold_spent(const client_session& session, int currency_item_id, std::int64_t amount);
		// HB-0794: a player death by its killing blow's cause.
		void statistics_note_death(const client_session& victim, const health_source& source, bool self_inflicted);
		// HB-0794 statistics_request: the Statistics tab opened (a snapshot now, at most one per push interval) or
		// closed (the pushes stop). Any other value is refused.
		void handle_statistics_request(client_session& session, const hb::shared::net::statistics_request& request,
		                               double now);
		// One statistics_snapshot to the owner, unless `owed` is false and nothing moved since the last; a session
		// whose lifetime read has not landed stays owed. False when nothing was sent.
		bool send_statistics_snapshot(client_session& session, double now);
		// The bundled pass: every push_seconds one snapshot per subscriber whose statistics moved (or is owed); between
		// passes only the owed ones a lifetime read just reached.
		void flush_statistics_pushes(double now);
		// Asks the config watcher on its own timer and swaps in what it returns.
		void poll_config_reload(double now);
		// --- the script files and text (HB-0395; world_runtime.cpp) ---
		// The settings files on the config's cadence; a change a creature filter may read relinks the creatures.
		void poll_script_settings(double now);
		// Once per sim tick: new script strings pushed to every client first, then the subtitle changes and notices
		// that may name them.
		void flush_script_text();
		// The script strings table as the script_strings cache resource, every locale; pushed when its hash moved.
		void publish_script_strings();
		// The two walks a state write reads, over the live script host.
		[[nodiscard]] scripts::script_state_store::instance_walks script_state_walks();

		// --- the barriers (db_off_tick 4.5): answer login once every write queued before its question landed ---
		// The live login link with this id, or nullptr once it closed.
		[[nodiscard]] hb::shared::net::connection* find_peer(std::uint64_t link_id);
		// Reads the whole character on the writer, in queue order, so a relog reads the rows its logout queued
		// (the preload is its own barrier); the answer waits for that read. `rereads` counts the reads before this one.
		void defer_preload(std::uint64_t link_id, const hb::shared::net::preload_request& request, int rereads);
		// The refusal a preload gets before anything is read: the world cannot save a new player right now.
		[[nodiscard]] std::optional<hb::shared::net::preload_response> unsaveable_refusal(
			const hb::shared::net::preload_request& request) const;
		// Answers a presence query after a barrier, so the login server deletes nothing still in flight.
		void defer_presence(std::uint64_t link_id, const hb::shared::net::character_presence_request& request);
		// The barriers' completions, on the tick: reserve (unless cancelled or the link gone) and answer, reading again
		// first when the character was written behind the barrier (up to preload_rereads_max); or settle the presence.
		void answer_preload(std::uint64_t link_id, const hb::shared::net::preload_request& request,
		                    std::uint64_t barrier_serial, int rereads, stored_character loaded);
		void answer_presence(std::uint64_t link_id, const hb::shared::net::character_presence_request& request,
		                     std::uint64_t barrier_serial);
		// Whether this character had a unit queued after the barrier numbered `barrier_serial`.
		[[nodiscard]] bool written_since(std::int64_t character_id, std::uint64_t barrier_serial) const;
		// The presence a barrier's completion reports: absent only when the character is neither in the world nor
		// reserved AND nothing of it was queued behind the barrier. Pure for the self-test.
		[[nodiscard]] static hb::shared::net::character_presence settled_presence(bool entered_session,
		                                                                          bool pending_reservation,
		                                                                          bool written_after_barrier);
		// Locate an owned inventory item by its wire row id; returns session.inventory.end() when the character does
		// not own it. The single lookup every inventory handler (move / equip / unequip / use / drop) shares.
		[[nodiscard]] static std::vector<hb::shared::net::inventory_item>::iterator
		find_inventory_item(client_session& session, std::uint64_t row_id);
		// THE ITEM INSTANCE LIFECYCLE (HB-0395): every row joins a session's list through enlist_inventory_item and
		// leaves through erase_inventory_item or unload_inventory, so each passes its fire point once.
		static void enlist_inventory_item(client_session& session, const hb::shared::net::inventory_item& item,
		                                  item_origin origin);
		// Drops the owned item with this row id from the session's list only; the caller owns the row.
		static void erase_inventory_item(client_session& session, std::uint64_t row_id,
		                                 item_departure cause = item_departure::consumed);
		// The character leaves the world: every row departs unloaded, and the list empties.
		static void unload_inventory(client_session& session);
		// THE one way a worn item goes back to the bag: the location flipped, then its fire point. The row is the
		// caller's.
		static void unequip_item(client_session& session, hb::shared::net::inventory_item& item, unequip_cause cause);
		// Splits the stack at `found` keeping `remaining` - <= 0 removes the row and the session entry
		// (invalidating `found`) - and appends the statement to `unit`. Shared by drop and sell.
		static void keep_or_remove_owned_stack(client_session& session,
		                                       std::vector<hb::shared::net::inventory_item>::iterator found,
		                                       int remaining, hb::shared::util::unix_seconds now, write_unit& unit,
		                                       item_departure cause = item_departure::consumed);
		// Persists a dragged item's panel position for an owned row id; free-floating layout, stored as given.
		void handle_inventory_move(client_session& session,
		                           const hb::shared::net::inventory_move_request& request);

		// Equips an owned bag item to its slot, bagging whatever it displaces (two-hand/off-hand conflicts
		// included), persists every touched row and re-sends the inventory.
		void handle_equip(client_session& session, const hb::shared::net::equip_request& request);
		// Take an equipped item off, back to the bag (location -> inventory at a default spot), persist, re-send.
		void handle_unequip(client_session& session, const hb::shared::net::unequip_request& request);
		// HB-0775: the first requirement `def` asks that the FULL stats miss (game::check_requirements); met = none.
		[[nodiscard]] hb::shared::game::requirement_check requirements_unmet_by(const client_session& session,
		                                                                      const item_definition& def) const;
		// HB-0775: the equip gate - an unmet requirement answers its equip_requires_* notice (the item and the value)
		// and re-sends the bag. True = refused.
		bool refuse_unmet_requirements(client_session& session, const item_definition& def);
		// HB-0775: every entered requirements_stale session sheds the worn items its full stats no longer meet, one
		// pass after another until none goes (an unequip may lower the stats); called on the poll before the pets.
		void settle_worn_requirements();
		// One worn item that no longer qualifies: to the bag, or dropped at the feet with the bag over its limit
		// (a bound item, or a full tile, stays in the bag), its row written, item_unequipped_requirements sent.
		void unequip_for_requirements(client_session& session, std::uint64_t row_id);
		// Uses a consumable: validates its on_item_use effect slot and the kind's cooldown (wall-clock ms, in memory),
		// runs the effect in loop time, consumes one use and re-sends the inventory.
		void handle_use_item(client_session& session, const hb::shared::net::use_item_request& request,
		                     double now);
		// HB-0597: uses an owned dye (a dye_item on_item_use effect) on another owned is_dyable item, bag or worn. The
		// colour change and the spent dye are one write unit; a refusal spends nothing and answers with a notice.
		void handle_use_item_on_item(client_session& session,
		                             const hb::shared::net::use_item_on_item_request& request, double now);
		// Runs one item's use-effect; healing goes through apply_health_delta as a positive delta, so healing and
		// damage share one entry point.
		// False when the effect refused (its notice sent): the use is then not spent (HB-0524). An effect with rows
		// of its own (a recipe note) appends them to `unit`, the unit that also spends the item.
		[[nodiscard]] bool apply_item_effect(client_session& session, const effect_definition& effect, double now,
		                                     write_unit& unit);
		// HB-0524: an item casts spell_id on its user through the normal resolution - no mana, no wind-up, no learn
		// gate; the silence, zone and one-ward (HB-0834 C.7) gates still refuse it with their notices. True when it
		// resolved.
		[[nodiscard]] bool cast_from_item(client_session& session, int spell_id, double now);
		// rejuvenate (HB-0834 C.7): value_min percent of max HP (the one health path) and of max MP, at once.
		void apply_rejuvenate_item_effect(client_session& session, const effect_definition& effect, double now);
		static constexpr int rejuvenate_percent_divisor = 100; // percent-of-max -> HP / MP points
		// remove_status (HB-0834 C.7): ends status_effect_id on the user, if present (the cure-poison path).
		void apply_remove_status_item_effect(client_session& session, const effect_definition& effect);
		void apply_heal_item_effect(client_session& session, const effect_definition& effect, double now);
		void apply_satiate_item_effect(client_session& session, const effect_definition& effect);
		// restore_mana / restore_stamina (HB-0450): `pool` is the session's current MP or SP, `maximum` its max.
		void apply_restore_item_effect(client_session& session, int& pool, int maximum, const effect_definition& effect);
		// cure_poison (HB-0466): ends the poison status, if any.
		void apply_cure_poison_item_effect(client_session& session);
		static constexpr std::string_view cure_poison_status_name = "poison"; // hb_world status_effects.internal_name
		// The worn slot an equip lands in: the item's own position, or a finger (10/11) for a ring - the requested
		// one, else the free one. none = the request names a slot the item cannot take.
		[[nodiscard]] hb::shared::game::equip_position resolve_equip_target(const client_session& session,
		                                                                    const hb::shared::net::inventory_item& item,
		                                                                    hb::shared::game::equip_position item_position,
		                                                                    std::uint8_t requested_slot) const;
		// Every item definition's color_id (HB-0450) is 0 or an appearance_colors id of usage item; false names the
		// first that is not; likewise every dye_item effect's colour (HB-0597). The boot refuses to serve on false.
		[[nodiscard]] bool item_tints_resolve(std::string& fault) const;
		// HB-0840: every loaded affix's tint is a palette item row and every poison affix names a loaded status.
		[[nodiscard]] bool affixes_resolve(std::string& fault) const;
		// The same check over any catalog (a /reload's fresh items): the first fault, empty when none.
		[[nodiscard]] static std::string affix_refs_fault(
			const item_service& items, const spell_service& spells,
			const std::vector<hb::shared::net::appearance_color_cache_row>& palette);
		// #6: a fresh catalog whose affix id now names another attribute (sharp_v1's id reused for an Evasion
		// row) would turn every carried copy into a different affix, so the /reload refuses it; the first such id,
		// empty when none. It compares every row each side READ, faulted ones too: a faulted affix's copies keep
		// their id (null_dead_affix_ids clears only rows that are gone), so fixing it may not repoint it. Only an id
		// the serving side never read is new.
		[[nodiscard]] static std::string affix_attribute_moved_fault(const item_service& fresh,
		                                                             const item_service& serving);
		// A /reload's vetting of a fresh items or spells catalog (sweep_hooks::vetted): items against the spells that
		// will serve after the sweep (the fresh ones only when they pass their own checks), spells against the items
		// serving by then (items swap first). Empty = no fault, or another group.
		[[nodiscard]] static std::string affix_reload_fault(
			content_group group, const content_build& fresh, const serving_content& serving,
			const std::vector<hb::shared::net::appearance_color_cache_row>& palette);
		// The appearance_colors rows the cache serves now.
		[[nodiscard]] std::vector<hb::shared::net::appearance_color_cache_row> serving_palette() const;

		// --- HB-0840 item affixes (world_runtime_affixes.cpp; item_affixes_contracts.md E) ---
		// A copy's affix as a mint writes it: the roll, the wire block, the after-tax unit value and its max durability.
		struct item_affix_copy
		{
			hb::shared::game::item_affix_roll roll;
			hb::shared::net::item_affix_block block;
			int unit_value = 0;
			int max_durability = 0;
		};
		[[nodiscard]] item_affix_copy affix_copy_of(const item_definition& def,
		                                            const hb::shared::game::item_affix_roll& roll) const;
		// The copy's affix when it is loaded and still admits the item's class; nullptr reads the copy plain (no
		// effect, tint or price), its stored roll kept.
		[[nodiscard]] const affix_definition* admitted_affix_of(const item_definition& def, int affix_id) const;
		// The row's wire affix block, unit value and max durability from the session's stored roll; true on a change.
		bool resolve_item_affix(client_session& session, hb::shared::net::inventory_item& item);
		// The row's stored roll; nullopt for a plain copy.
		[[nodiscard]] static std::optional<hb::shared::game::item_affix_roll> item_affix_of(const client_session& session,
		                                                                                    std::uint64_t row_id);
		// D11: a copy's value, items.value under its affix's price rule (the type's value for a plain copy).
		[[nodiscard]] int copy_value(const item_definition& def, int affix_id) const;
		// The copy's after-tax unit value: the sale and repair basis.
		[[nodiscard]] int taxed_copy_value(const item_definition& def, int affix_id) const;
		// Plan sect. 9: the colour a copy shows; with_type false answers 0 instead of the type's own (ground items).
		[[nodiscard]] int copy_tint(const item_definition& def, int dye, int affix_id, bool with_type) const;
		// F.8: the stored affix while hb_world still holds its row, else nullopt (the base item). Every carrier write and
		// load reads through it, so no write names a deleted affix.
		[[nodiscard]] std::optional<hb::shared::game::item_affix_roll> live_affix(
			const std::optional<hb::shared::game::item_affix_roll>& roll) const;
		// F.8: every in-memory copy whose affix row is gone becomes the base item: bags, worn, storage, mail letters,
		// ground items and buy-back rows; returns how many. The resend and the Critical clamp follow
		// (refresh_inventories).
		std::size_t drop_removed_affixes();
		// F.8, first on every content sweep whatever the items verdict: the ids the reader saw prune the catalog's,
		// then drop_removed_affixes, and a resend is owed when a copy reverted. A pruned id queues the F.10 cleanup.
		void apply_affix_rows(const content_build& content);
		// F.10, at boot and on a sweep that pruned an id: one queued update per carrier clears every affix_id the
		// catalog's rows do not hold (dead_affix_cleanup_ops), behind every write queued before it.
		void null_dead_affix_ids();
		// D4, F.2: one store roll for this item (the rarest-first walk over the entries its class admits); the affix
		// only, nullopt = no affix.
		[[nodiscard]] std::optional<hb::shared::game::item_affix_roll> roll_affix_from(
			const affix_store_definition& store, const item_definition& def);
		// A fresh copy's durability: full at its own maximum (a Strong copy holds more than the type's).
		[[nodiscard]] int fresh_durability(const item_definition& def,
		                                   const std::optional<hb::shared::game::item_affix_roll>& roll) const;
		// Every item definition's mastery_id (HB-0489) names a row of the loaded mastery roster; false names the first
		// that does not. The boot refuses to serve on false.
		[[nodiscard]] bool item_masteries_resolve(std::string& fault) const;
		// Every item's effect slots (HB-0630): each non-zero slot names an item_effects row; on_attack and cast_on_attack
		// pair only with each other, on a melee weapon slot; a cast_on_self / cast_on_attack spell is castable. False names
		// the first fault. The boot refuses to serve on false. Static over the two catalogs for the self-test.
		[[nodiscard]] static bool item_effects_resolve(const item_service& items, const spell_service& spells,
		                                               std::string& fault);
		// Streams the player's private SP and hunger (vitals_update) after running or eating changes them; HP has
		// its own entity_hp channel.
		void send_player_vitals(client_session& session);
		// The most critical strikes a level allows (HB-0424): floor(level / levels_per_critical_strike).
		[[nodiscard]] int critical_strike_cap(int level) const;
		// HB-0840 E.6: the level's cap + the worn Critical affix's +N (clamped to the wire's u8). Every pool reader
		// uses this one; equip grants nothing, the regen fills to it.
		[[nodiscard]] int critical_strike_cap(client_session& session);
		// Clamps the pool to the cap at once (an unequip, a break) and pushes vitals when the pool or cap moved;
		// never touches the regen clock, so a swap hands no strike.
		void clamp_critical_strikes(client_session& session);
		// The minute clock: clamps to the cap, grants one when due, and pushes a vitals_update when the count or its
		// cap differs from what the client last got.
		void regen_critical_strikes(client_session& session, double now);
		// HB-0840 E.6: clamps every entered critical_strikes_stale session to its cap (a Critical affix came off). On
		// the 2 ms poll, so the pool drops as the piece comes off.
		void settle_critical_strikes();

		// --- special items (HB-0856..0863, special_items_contracts.md E; world_runtime_special_ability.cpp) ---
		// The one worn ability item and its row (the first in equip_position order); nullopt when none. A broken one
		// still counts (HB-0867: it is worn, so it holds the one-ability slot) but cannot be switched on.
		struct worn_ability
		{
			const hb::shared::net::inventory_item* item = nullptr;
			const effect_definition* effect = nullptr;
		};
		[[nodiscard]] std::optional<worn_ability> worn_ability_of(const client_session& session) const;
		// E.2 (one ability item worn) is the special_ability uniqueness group since HB-0843 (equip_limit_breach,
		// shed_unique_worn).
		// Every entered special_items_stale session: resolves the worn ability (worn / removed / a changed row) and the
		// Blood max-HP cut. On the 2 ms poll, after the worn requirements.
		void settle_special_items(double now);
		void settle_special_items(client_session& session, double now);
		// E.1's timers (expiry, ready) on a ~1 s pass, never per tick.
		void sweep_special_abilities(double now);
		void sweep_special_ability(client_session& session, double now);
		// special_ability_request: switch the worn ability on (and store the timer), or refuse with notice 80 / 81 /
		// 82, or 7 for a broken item.
		void handle_special_ability_request(client_session& session, const hb::shared::net::special_ability_request&,
		                                    double now);
		// HB-0868: the stored timer onto the session clock at entry, `unix_now_ms` the wall clock at `now`. Inside the
		// window the rest is active; past it the cooldown runs to ready_at; past that (or no row) it is ready.
		static void restore_special_ability_timer(client_session& session,
		                                          const std::optional<stored_ability_timer>& stored, double now,
		                                          std::int64_t unix_now_ms);
		// User ruling 2026-11-04 (1999): the active window ends now, the cooldown kept; the row is rewritten. False when
		// no window was running.
		bool end_special_ability_window(client_session& session, double now);
		// HB-0868: the restored timer capped to `effect` (active <= now + lifetime, ready <= active + cooldown), the row
		// rewritten when it moved.
		void cap_special_ability_timer(client_session& session, const effect_definition& effect, double now);
		// The session's timer stored as its row (overwrite), now.
		void store_special_ability_timer(const client_session& session, double now);
		// HB-0868: the session's timer as the row to store (wall clock), `unix_now_ms` the wall clock at `now`.
		[[nodiscard]] static stored_ability_timer special_ability_timer_row(const client_session& session, double now,
		                                                                    std::int64_t unix_now_ms);
		// Sends the owner its special_ability_state (W.1) with `cause`.
		void send_special_ability_state(client_session& session, hb::shared::net::special_ability_cause cause,
		                                double now);
		// E.12: the timer is cleared (window and cooldown, the stored row removed: HB-0868); false when no ability
		// item is worn.
		bool make_special_ability_ready(client_session& session, double now);
		// Whether the session's ability of `kind` is switched on at `now`.
		[[nodiscard]] static bool special_ability_active(const client_session& session, hb::shared::game::item_effect kind,
		                                                 double now);
		// The largest kind 38 percent on a worn, unbroken item (E.7); 0 = none.
		[[nodiscard]] int worn_max_hp_penalty_pct(const client_session& session) const;
		// E.4: the attacker's chill / paralyze ability lands on `target` (a living player) unless it already holds it.
		void apply_ability_status(const client_session& attacker, client_session& target, double now);
		// E.5: a player's landed blow on a wearer whose break ability is on breaks the attacker's weapon.
		void apply_ability_weapon_break(client_session& attacker, const client_session& target, double now);
		// E.3: the half-health floor of a landed blow on a player while the attacker's ability is on.
		[[nodiscard]] static int half_health_strike_damage(const client_session& attacker, const client_session& target,
		                                                   int damage, double now);
		// E.9: the raw damage against a creature in the profile's category; unchanged otherwise.
		[[nodiscard]] int category_scaled_damage(const session_combat_profile& profile, const npc* target_npc,
		                                         int raw) const;
		// E.8: the day or night flat bonus the profile grants under the sky's phase now.
		[[nodiscard]] int day_night_damage_bonus(const session_combat_profile& profile) const;
		// S.6: the special-item load faults, over the three catalogs; false names the first. The boot refuses on false.
		[[nodiscard]] static bool special_items_resolve(const item_service& items, const spell_service& spells,
		                                                const creature_service& creatures, std::string& fault);

		// Spend one activation of an owned item into the caller's unit: bump its usage count (held in the session)
		// and, once it reaches max_usage, destroy one unit (a stack loses one; the last unit's row + entry go).
		void append_item_usage(client_session& session, hb::shared::net::inventory_item& item,
		                       const item_definition& def, hb::shared::util::unix_seconds now, write_unit& unit);
		// Re-send the character's full owned-item snapshot (after an equip/unequip changes locations).
		void send_inventory_snapshot(client_session& session);
		// The player's VISIBLE worn set (display_id + slot for every equipped item) - what observers need to draw
		// the on-character overlay. Rides on entity_appeared (first sighting) and the broadcast below.
		[[nodiscard]] std::vector<hb::shared::net::worn_item> build_worn(const client_session& session) const;
		// HB-0858 W.5: each worn piece's game::item_glow, in build_worn's order (the same pieces, the same filter).
		[[nodiscard]] std::vector<std::uint8_t> build_worn_glow(const client_session& session) const;
		// Tell every observer who already sees this player that its worn equipment changed (full replace). The
		// player itself is skipped - it gets its own inventory_update. Called after an equip/unequip.
		void broadcast_equipment_change(client_session& player);
		// HB-0869: the special_ability_aura (as a u8) the player's live window shows at `now`; 0 = none.
		[[nodiscard]] static std::uint8_t ability_aura_of(const client_session& session, double now);
		// HB-0869: when the aura changed since the viewers were told, send entity_equipment_updated to the viewers
		// AND the wearer. Called from every special-ability state change (start, expiry, early end, removal, ready).
		void refresh_ability_aura(client_session& session, double now);
		// HB-0869: tell only the wearer its own live aura again (world entry and a map change reset the client's copy).
		void resend_own_ability_aura(client_session& session, double now);
		// HB-0869: the entity_equipment_updated carrying `aura` for the session's current worn set.
		[[nodiscard]] hb::shared::net::entity_equipment_updated ability_aura_message(const client_session& session,
		                                                                             std::uint8_t aura) const;
		// Pushes a player's HP to them and every observer; every HP change calls it, since a damage number without
		// the remaining HP cannot be read.
		void broadcast_entity_hp(client_session& subject);
		// Streams a player's mutable identity and pose (faction, engagement, criminal count, stance, dead) to them
		// and their observers, whole and never as a delta.
		void broadcast_status(const client_session& subject);
		// Adopts a peace/combat pose, streaming it when it flips. Called by handle_stance_change and by
		// handle_attack's per-swing latch, the safety net for a lost stance_change_request.
		void adopt_combat_stance(client_session& session, bool combat);
		// The client drew or sheathed its weapon: gated like a swing, adopted and broadcast. A refusal is silent;
		// the client renders what comes back.
		void handle_stance_change(client_session& session, const hb::shared::net::stance_change_request& request,
		                          double now);
		// The stance gate itself, with no broadcast: true when `combat` is to be adopted now; a request inside the
		// flood floor is held as pending instead of dropped, so the final pose is always the last one asked for.
		[[nodiscard]] static bool accept_stance_request(client_session& session, bool combat, double now);
		// The held stance once the flood floor has passed, cleared as it is returned; nullopt when none is due.
		[[nodiscard]] static std::optional<bool> take_due_stance(client_session& session, double now);
		// The attack's stance latch: true when `combat` may be adopted from an attack, i.e. no explicit request is
		// held and none landed within stance_request_outranks_latch_seconds. Never touches a held request.
		[[nodiscard]] static bool attack_may_latch_stance(const client_session& session, bool combat, double now);
		// Applies every held stance whose flood floor has passed (the 20 Hz tick).
		void flush_pending_stances(double now);
		// Tells every observer which way this player now faces (entity_facing_changed); the turner is not echoed.
		void broadcast_facing(const client_session& subject);
		// The client turned in place: silently refused or adopted and broadcast, with the thinnest gate list of any
		// request, rate-limited by facing_change_min_interval_seconds.
		void handle_facing_change(client_session& session, const hb::shared::net::facing_change_request& request,
		                          double now);

		// --- the criminal brand (.claude/design/combat_design.md section 1 + Resolved fork 1) ---

		// Opens or refreshes the victim's mutual-combat window against `aggressor`, unless the striker is itself
		// retaliating (that keeps the exemption one-sided). A 0 s window records nothing; static for the self-test.
		static void note_pvp_aggression(client_session& victim, client_session& aggressor, double window_seconds,
		                                double now);
		// Whether `subject` currently holds a live mark naming `aggressor_id` - i.e. that player struck them
		// first and the window has not closed. Drops expired marks as it walks the list.
		[[nodiscard]] static bool is_retaliating_against(client_session& subject, std::uint32_t aggressor_id,
		                                                 double now);
		// Is this harm the victim's own doing? Keyed on the causer's id, so it holds for a source with no live
		// session; the one definition apply_health_delta and the aggression record share.
		[[nodiscard]] static bool harm_is_self_inflicted(const health_source& source, std::uint32_t victim_id);
		// The blow's aggression rule: a harm that took something, from a live player who is not the victim, makes
		// that player the aggressor. Faction is not a term; attack_permission_of already gated it.
		// HB-0431: the blow's source with a present summoner standing in for their summon, so a summon's harm to a
		// player is judged (aggression, murder) as the summoner's own. Any other source comes back unchanged.
		[[nodiscard]] health_source summoner_standing_in(const health_source& source);
		static void note_harm_aggression(client_session& victim, const health_source& source, bool harmed,
		                                 double window_seconds, double now);
		// A harmful status is an attack (user, 2026-09-10; spells.md 4.77): an applied affliction on a player,
		// judged by the blow's rule with the status's author as the source. Both status resolvers call it.
		static void note_status_aggression(client_session& victim, client_session* author, const status_source& source,
		                                   bool affliction, bool applied, double window_seconds, double now);
		// Judge one player-vs-player KILL and brand the killer if it was murder. The brand is decided here and
		// nowhere else; every other site only reads criminal_count.
		void judge_player_kill(client_session& killer, client_session& victim, double now);

		// --- ground items (drop / pickup / streaming / despawn) ---

		// Loads gamedata ground_items at boot (an unknown item_id is dropped and logged) and seeds the id allocator
		// past the highest stored id. Ground items are not regenerable.
		void load_ground_items(hb::shared::db::database& gamedata);
		// Reconciles one observer's ground-item interest set against its AOI - every item in range, not just tile
		// tops, so the next item shows the instant a top is taken.
		// `fresh_instance_id` names the one item that just landed: its appear carries the fresh flag (0 = none).
		void stream_ground_items(client_session& observer, std::uint32_t fresh_instance_id = 0);
		// Drops an owned bag item onto the player's tile (refused with a notice at the per-tile cap), removes its
		// row, and streams it to the owner and nearby observers.
		void handle_drop(client_session& session, const hb::shared::net::drop_item_request& request);
		// Picks up the top item on the player's own tile (owner window, range and bag limit checked, a notice on
		// each refusal) through take_top_ground_item.
		void handle_pickup(client_session& session, const hb::shared::net::pickup_request& request);
		// Takes the top ground item on one tile into one player's bag - the whole of a pickup, with the tile as a
		// parameter so Possession (#26; spells.md 4.50 item 29) is the same code. `detail` gets a one-line account.
		// A stack that only partly fits is taken in part: the rest stays on the ground (user, 2026-10-01).
		[[nodiscard]] bool take_top_ground_item(client_session& session, std::int64_t map_id, int x, int y,
		                                        bool enforce_owner_window, std::string& detail);
		// Remove every ground item whose despawn_at has passed (a per-tick sweep, independent per item): delete
		// its row and broadcast its vanish to observers who knew it.
		void despawn_ground_items();
		// Send the player a brief action-rejection reason (drop onto a full tile, pickup with a full bag, ...).
		// subject_item_id: the item it names (HB-0506); required_value: the value it quotes (HB-0775); 0 = none.
		void send_action_notice(client_session& session, hb::shared::net::notice_code code,
		                        std::uint32_t subject_item_id = 0, std::uint16_t required_value = 0);
		// Build the appeared-message for a ground item (the one place the wire shape is filled, shared by the
		// AOI stream and a fresh drop).
		[[nodiscard]] hb::shared::net::ground_item_appeared make_ground_item_appeared(const ground_item& item) const;
		// The one way an item reaches the ground (a drop or a conjured item): z-stacked and streamed, its insert
		// appended to `unit`. Returns the instance id, or 0 at per_tile_max; a nullopt owner/durability is NULL.
		// `color_id` is the copy's dye (HB-0603), restored on pickup; 0 = the type's own colour.
		// HB-0840: `affix` is the copy's stored roll, written to the ground row and restored on pickup.
		std::uint32_t spawn_ground_item(std::int64_t map_id, int x, int y, const item_definition& def,
		                                int quantity, std::optional<int> durability,
		                                std::optional<std::int64_t> owner_character_id, write_unit& unit,
		                                std::uint16_t color_id = 0,
		                                const std::optional<hb::shared::game::item_affix_roll>& affix = std::nullopt,
		                                const item_identity& identity = {});
		// Tell every observer that already knows this item that it vanished, and forget it from their sets.
		void broadcast_ground_item_vanished(std::uint32_t instance_id);
		// Takes one ground item out of m_ground_items (and its uiid out of m_ground_item_uiids); the row is the caller's.
		void forget_ground_item(std::uint32_t instance_id);
		// A ground copy's ground_items columns, its provenance link included (NULL for a stack).
		[[nodiscard]] static hb::shared::db::fields ground_row_fields(const ground_item& item);

		// --- HB-0885 item provenance and dupe quarantine (world_runtime_provenance.cpp) ---

		// A whole item: one unit per row (max_stack 1) or an affixed copy. Only whole items carry a stable id.
		[[nodiscard]] static bool is_whole(const item_definition& def, bool affixed);
		// The held row's definition and affix, asked the same way.
		[[nodiscard]] bool is_whole_held(const client_session& session, const hb::shared::net::inventory_item& item) const;
		// A whole item leaving play for good: equipment keeps its provenance as destroyed (5), anything else loses it.
		// Appended after the row's own removal (a ground or buy-back row's key needs that order). Nothing for a stackable.
		// Only while provenance still names `expected`, the holder the row was taken from (never a quarantine's 4).
		void queue_whole_item_destroyed(write_unit& unit, item_uiid uiid, const item_definition& def, bool affixed,
		                                item_holder expected);
		// A uiid the verdict holds: every hand-off, use and destruction of it is refused until the verdict lands. A
		// stack (none) is never frozen.
		[[nodiscard]] bool item_frozen(item_uiid uiid) const;
		// The hand-off's refusal (its compare-and-swap or a key) sends `uiid` to the verdict; an earlier on_refused runs
		// first.
		void watch_handoff(write_unit& unit, item_uiid uiid);
		// Freezes `uiid` and queues the verdict read behind every unit already queued. Once per uiid at a time; a `reread`
		// (after a refused quarantine) is bounded by item_verdict_rereads_max.
		void begin_item_verdict(item_uiid uiid, std::string_view cause, bool reread = false);
		// The read's answer on the tick: 2+ live copies are quarantined, 1 is repaired (HB-0892: 1 with no provenance is
		// forged and quarantined), 0 is logged.
		void apply_item_verdict(item_uiid uiid, const item_copies& found);
		// Every copy into item_quarantine, every resolved holder flagged, provenance at 4: one atomic unit.
		void quarantine_item_copies(item_uiid uiid, const item_copies& found);
		// Takes every in-memory copy of `uiid` out of play silently, except the one the database holds (`kept`).
		void drop_item_from_memory(item_uiid uiid, const item_copy* kept);
		// World entry: sends to the verdict every id the database or the ground holds more than once, and (HB-0892)
		// every whole row with no provenance - a forged copy, unless a refused boot left its type unrecorded.
		void check_entry_items(client_session& session, const item_presence& presence, write_unit& fixups);
		// Boot, after the ledger: a whole ground row with no uiid of a type made whole at this boot gets one (origin
		// unknown, D5); any other is forged and quarantined (HB-0892).
		void adopt_ground_items();
		// A unit touching several characters' rows: each is "written since" a barrier queued before it.
		void enqueue_characters_unit(write_unit unit, const std::vector<std::int64_t>& characters);
		// The refused hand-off's undo: memory put back as the database still holds it, so no ghost and no lost copy
		// waits for a relog. Each runs before the verdict the refusal starts.
		struct bag_copy
		{
			hb::shared::net::inventory_item item;
			std::optional<hb::shared::game::item_affix_roll> affix;
			int usage_count = 0;
		};
		[[nodiscard]] bag_copy bag_copy_of(const client_session& session, const hb::shared::net::inventory_item& item) const;
		// The bag row the unit took comes back (a worn one into the bag, its row told so in `fix`); offline, nothing.
		void restore_bag_copy(std::int64_t character_id, const bag_copy& copy, write_unit& fix);
		// The units a grant added to `item_id`'s rows since `before` leave memory again: a minted row goes, a topped-up
		// stack is written back in `fix`.
		void withdraw_granted_rows(std::int64_t character_id, int item_id,
		                           const std::unordered_map<std::uint64_t, std::int64_t>& before, write_unit& fix);
		// HB-0845: a bag as a unit found it, so a refusal takes back exactly that unit's change.
		struct bag_mark
		{
			std::int64_t character_id = 0;
			std::unordered_map<std::uint64_t, bag_copy> rows;
			bool online = true; // false: no session held the bag (a correction names only parked stacks)
		};
		// HB-0845: one row a unit changed: made, taken away (as it was), or kept with its quantity and wear moved.
		struct bag_row_change
		{
			std::uint64_t row_id = 0;
			bool minted = false;
			std::optional<bag_copy> removed;
			std::int64_t quantity_delta = 0;
			int durability_delta = 0;
		};
		[[nodiscard]] bag_mark mark_bag(const client_session& session) const;
		// HB-0845: what changed in the bag since `before`, row by row.
		[[nodiscard]] static std::vector<bag_row_change> bag_changes_since(const bag_mark& before,
		                                                                   const client_session& session);
		// HB-0845: chains an on_refused onto `unit` that takes the bag's change since `before` back out of memory (a
		// later change kept) and writes the rows it corrects. Call after the unit's last bag change, before enqueue.
		void undo_bag_on_refusal(write_unit& unit, const client_session& session, const bag_mark& before);
		// HB-0845: the refused unit's changes withdrawn: a made row goes, a taken row comes back, a kept row moves back
		// by the unit's own delta; offline, nothing (the next load reads what the database kept).
		void withdraw_bag_changes(std::int64_t character_id, const std::vector<bag_row_change>& changes);
		// HB-0845: mark_bag for a character who may be offline (then a mark with online false).
		[[nodiscard]] bag_mark mark_bag_of(std::int64_t character_id) const;
		// HB-0845: a bag row leaves memory with everything keyed to it (taken off first when worn).
		static void forget_bag_row(client_session& session, std::uint64_t row_id);
		// HB-0845: one row a correction unit wrote: the units it added and the row as it left it.
		struct corrected_row
		{
			std::uint64_t row_id = 0;
			bool minted = false;
			bool removed = false;
			std::int64_t added = 0;
			std::int64_t quantity = 0;
			int durability = 0;
		};
		// HB-0845: how often a refused correction's absolute writes are tried again before the rows are logged lost.
		static constexpr int correction_retries = 3;
		// HB-0845: a correction unit (the fix a refusal writes) holds its character until it settles. Refused too, what
		// it added leaves memory (a loss logged at ERROR, never a copy) and what it took away is written again. Call
		// after its last bag change, before enqueue.
		void guard_correction(write_unit& fix, const bag_mark& before);
		void guard_corrected_rows(write_unit& fix, std::int64_t character_id, bool online, std::vector<corrected_row> rows,
		                          int retries_left);
		void refuse_correction(std::int64_t character_id, bool online, const std::vector<corrected_row>& rows,
		                       int retries_left);
		// HB-0845: whether an economy action waits: the database out of reach past persistence.economy_pause_seconds.
		// Logs the refusal (`what`); the caller answers "try again" in its own reply.
		[[nodiscard]] bool economy_paused(const client_session& session, std::string_view what) const;
		// HB-0845: what a learn or a discovery added to the session (its rows in the same unit).
		struct learned_undo
		{
			std::vector<int> spells;
			std::vector<std::int64_t> professions;
			std::vector<std::int64_t> recipes;
		};
		// HB-0845: chains an on_refused onto `unit` that forgets `learned` again (after any earlier handler, so a bag
		// undo gives the charge back first).
		void undo_learning_on_refusal(write_unit& unit, std::int64_t character_id, learned_undo learned);
		// HB-0845: the session forgets what the refused unit taught it, and the client is told; offline, nothing.
		void withdraw_learning(std::int64_t character_id, const learned_undo& learned);
		// HB-0845: the recipe ids `session` knows now and did not in `before` (both sorted).
		[[nodiscard]] static std::vector<std::int64_t> recipes_added_since(const std::vector<std::int64_t>& before,
		                                                                   const client_session& session);
		// HB-0845: the piles a unit placed from `first_id` on leave memory if it is refused (their inserts never landed).
		void undo_piles_on_refusal(write_unit& unit, std::uint32_t first_id);
		// The ground copy as it stood (the same instance id and uiid), streamed again.
		void restore_ground_copy(const ground_item& original);
		// A drop's on_refused: the placed ground copy goes, the bag row comes back (both drop paths share it).
		[[nodiscard]] persistence_completion drop_undo(std::int64_t dropper, std::uint32_t placed, bag_copy kept);
		// A pool row's buyback_history columns, its provenance link included (NULL for a stack).
		[[nodiscard]] static hb::shared::db::fields buyback_row_fields(const client_session& session,
		                                                               const buyback_pool_row& row);
		// A refused sale (world_runtime_shops.cpp): the row, the pool rows it evicted, the credit and the town's cut.
		struct shop_sale_undo
		{
			std::int64_t character_id = 0;
			std::int64_t account_id = 0;
			bag_copy sold;
			std::int64_t pool_row_id = 0; // 0 = not tracked
			std::vector<buyback_pool_row> evicted;
			std::int64_t credited = 0;
			std::uint64_t unlanded_gold_row_id = 0; // a gold stack the sale minted; 0 = topped up
			std::uint64_t escrow_token = 0;       // the credit's escrow (m_shop_sales); 0 = no credit
			std::optional<hb::shared::game::faction> town;
			std::int64_t town_gold = 0;
		};
		void revert_shop_sale(const shop_sale_undo& undo);
		// A refused buy-back: the pool row as it stood, the bag rows it gained, the charge (emptied stacks named).
		struct shop_buyback_undo
		{
			std::int64_t character_id = 0;
			std::int64_t account_id = 0;
			int item_id = 0;
			buyback_pool_row pooled;
			std::int64_t price = 0;
			std::unordered_map<std::uint64_t, std::int64_t> bag_before;
			std::vector<std::uint64_t> spent_gold_row_ids;
		};
		void revert_shop_buyback(const shop_buyback_undo& undo);
		// A whole row of more than one unit. HB-0892: no path writes one, so the row keeps one unit (and its id) and the
		// extra units are forged copies, quarantined under one fresh id with the holder flagged. Split one row a unit
		// (HB-0885) only for a type made whole at this boot (ground) or one a refused boot left unrecorded.
		void split_whole_ground_rows();
		void split_whole_bag_rows(client_session& session, write_unit& fixups);
		// `adopted_now`: the legacy pool rows check_entry_items gave an id at this entry (they split as before).
		void split_whole_pool_rows(client_session& session, write_unit& fixups, const std::set<item_uiid>& adopted_now);
		// A whole ground copy's item_quarantine columns, `quantity` units of it.
		[[nodiscard]] static hb::shared::db::fields ground_quarantine_fields(const ground_item& item, int quantity);
		// A whole ground row a boot may still split or give an id: a type made whole at this boot (or left unrecorded).
		[[nodiscard]] bool ground_row_legacy(const ground_item& item) const;
		// The extra units of one row into item_quarantine: `copy` is the source's columns (source kind and row, the
		// item state, the extra quantity); the fresh uiid's provenance reads quarantined; an account holder is flagged.
		// False (nothing queued, logged) once uiids ran out.
		bool quarantine_extra_units(write_unit& unit, hb::shared::db::fields copy, std::int64_t item_id,
		                            std::optional<std::int64_t> account_id, std::optional<std::int64_t> character_id);

		// --- HB-0898 item identity: uiids, the stack rule, the boot sweep (world_runtime_provenance.cpp) ---

		// THE MINT OF A WHOLE ITEM: a fresh uiid and its provenance row (`holder`), appended to `unit` ahead of the row
		// that will link to it. nullopt = refused (uiids ran out, logged rate-limited); nothing appended.
		[[nodiscard]] std::optional<item_uiid> mint_whole_identity(write_unit& unit, std::int64_t item_id,
		                                                           const item_creation& creation, item_holder holder,
		                                                           std::int64_t now);
		// The same over a caller's sequences (the static grant path).
		[[nodiscard]] static std::optional<item_uiid> mint_whole_identity(item_id_sequences& ids, write_unit& unit,
		                                                                  std::int64_t item_id,
		                                                                  const item_creation& creation, item_holder holder,
		                                                                  std::int64_t now);
		// THE STACK RULE: a whole copy (max_stack 1, or affixed) links to provenance, a stack never does. A breach is
		// logged ERROR with the row, the item and the uiid.
		[[nodiscard]] static bool check_link_rule(const item_definition& def, bool affixed, item_uiid link,
		                                          std::int64_t row_id);
		// Every player_items insert: the rule held, the row (with its link) appended to `unit`. False = refused,
		// nothing appended: the caller grants nothing of that row.
		// A link set on an existing row (S6, an adoption): the same guard; false = refused, nothing appended.
		[[nodiscard]] static bool queue_item_row_link(write_unit& unit, const item_definition& def, bool affixed,
		                                              std::uint64_t row_id, item_uiid link);
		[[nodiscard]] static bool queue_item_row_insert(write_unit& unit, const item_definition& def, bool affixed,
		                                                std::int64_t row_id, item_uiid link, hb::shared::db::fields values);
		// The held copy's uiid (none for a stack).
		[[nodiscard]] static item_uiid uiid_of(const hb::shared::net::inventory_item& item)
		{
			return static_cast<item_uiid>(item.uiid);
		}
		// Boot, after S6 and before serving: every player_items row breaking the stack rule (a whole row with no link,
		// a stack row with one) is quarantined, flagged and logged, and the world serves. False only for a failed read.
		// Types S6's refused unit left to the fallback are skipped (logged).
		[[nodiscard]] bool sweep_item_links(row_source& source);
		// World entry (HB-0898): a whole bag row with no link no path made: quarantined whole, out of memory, the holder
		// flagged.
		void quarantine_unlinked_bag_row(client_session& session, std::uint64_t row_id, write_unit& fixups);
		// HB-0894: the same for a whole buy-back row with no link, once every legacy one has been deleted.
		void quarantine_unlinked_pool_row(client_session& session, std::int64_t row_id, write_unit& fixups);
		// HB-0894: boot - whether the gamedata migration that deletes every legacy unlinked whole buy-back row is applied.
		void note_buyback_legacy_drop(const hb::shared::db::database& gamedata);
		// Boot: a whole ground row with no id, of a type that was whole before this boot: forged, quarantined whole.
		void quarantine_unrecorded_ground_row(write_unit& unit, const ground_item& item);

		// --- HB-0887 the stackable ledger (world_runtime_ledger.cpp; S6 in world_runtime_ledger_open.cpp) ---

		// A type the ledger covers (S6: stackable at boot). An affixed copy is whole and never ledgered: callers ask.
		[[nodiscard]] bool is_ledgered_type(int item_id) const;
		[[nodiscard]] static ledger_account bag_of(std::int64_t character_id);
		[[nodiscard]] static ledger_account letter_of(std::int64_t letter_id);
		[[nodiscard]] static ledger_account storage_of(std::int64_t account_id); // HB-0896: both warehouse tabs
		[[nodiscard]] static ledger_account ground_of(std::uint32_t instance_id);
		[[nodiscard]] static ledger_account buyback_of(std::int64_t row_id);
		[[nodiscard]] static ledger_account treasury_of(hb::shared::game::faction town);
		// THE POSTINGS, called once the move has changed the stacks, into the move's own unit (made atomic): both sides'
		// absolute balances, the deltas a refusal takes back, and both sides marked for the settle check. A side not
		// loaded is logged and nothing is posted; 0 or a type the ledger does not cover posts nothing.
		void ledger_mint(write_unit& unit, ledger_account to, int item_id, std::int64_t quantity, ledger_source reason);
		void ledger_burn(write_unit& unit, ledger_account from, int item_id, std::int64_t quantity, ledger_sink reason);
		void ledger_move(write_unit& unit, ledger_account from, ledger_account to, int item_id, std::int64_t quantity,
		                 ledger_move_kind kind);
		// THE OVERDRAFT REFUSAL, asked before a voluntary debit: false when the ledger holds less than `quantity` of
		// `item_id` in `from`. Recorded (check point 4); grace adopts the stack so a retry works, enforce corrects it.
		[[nodiscard]] bool ledger_covers(ledger_account from, int item_id, std::int64_t quantity, std::int64_t cause);
		// The bag's units of `item_id` the ledger lets go: the smaller of the stack and its balance.
		[[nodiscard]] std::int64_t ledger_spendable(const client_session& session, int item_id, std::int64_t held) const;
		// A stack that changed outside a posting: the next settle checks it.
		void ledger_touch(ledger_account account, int item_id, std::int64_t cause = 0);
		// Every ledgered type the bag holds or the ledger says it holds: each inventory snapshot asks the settle.
		void ledger_touch_bag(const client_session& session);
		// The posting both forms share.
		void ledger_post(write_unit& unit, ledger_account from, ledger_account to, int item_id, std::int64_t quantity,
		                 std::int64_t cause);
		// Once per loop pass: every touched account's stack against its balance, in one unit, and any re-write a
		// refusal left waiting. A refused settle or re-write backs both off for ledger_refusal_backoff_seconds.
		void settle_ledger();
		// The worker's hook for a refused unit: its postings leave the mirror and those balances are re-written now.
		void undo_ledger_postings(const std::vector<ledger_delta>& postings);
		// The mirror's balances of `keys` written absolutely, in their own unit; a refusal keeps them for the settle.
		void enqueue_ledger_rewrite(std::set<ledger_key> keys);
		// HB-0891: the updated_at a write of `key` carries: its kept time (m_ledger_kept_stamps) unless an adopting
		// settle of it is queued, else `now`.
		[[nodiscard]] std::optional<std::int64_t> ledger_written_at(const ledger_key& key, std::int64_t now) const;
		// HB-0891: a barrier behind an adopting settle: each key whose token is still queued landed, and keeps no time.
		void finish_ledger_stamp_settles(const std::vector<std::pair<ledger_key, std::uint64_t>>& settles);
		// What the holder holds of `item_id` in memory; nullopt when the holder is not here to count (offline, unknown).
		[[nodiscard]] std::optional<std::int64_t> ledger_actual(ledger_account account, int item_id) const;
		[[nodiscard]] std::optional<std::int64_t> ledger_bag_actual(std::int64_t character_id, int item_id) const;
		// A bag's carried units of one type, affixed copies aside.
		[[nodiscard]] static std::int64_t ledger_bag_units(const client_session& session, int item_id);
		[[nodiscard]] std::optional<std::int64_t> ledger_letter_actual(std::int64_t letter_id, int item_id) const;
		[[nodiscard]] std::int64_t ledger_ground_actual(std::uint32_t instance_id, int item_id) const;
		[[nodiscard]] std::optional<std::int64_t> ledger_buyback_actual(std::int64_t row_id, int item_id) const;
		[[nodiscard]] std::optional<std::int64_t> ledger_treasury_actual(std::int64_t faction, int item_id) const;
		// HB-0896: every storage row of the account in memory (both tabs of every character), affixed copies aside;
		// nullopt while its warehouse is not loaded.
		[[nodiscard]] std::optional<std::int64_t> ledger_storage_actual(std::int64_t account_id, int item_id) const;
		// The session holding an account, for a correction's who; nullptr for ground and treasury, or offline.
		[[nodiscard]] const client_session* ledger_holder_session(ledger_account account) const;
		// A mismatch: recorded and logged; grace (ledger.enforce off) adopts the stack, enforce sets the stack to the
		// ledger and flags an account holder. Into `unit`. `entering` names a bag's session before it has entered.
		void correct_ledger(write_unit& unit, const ledger_key& key, std::int64_t actual, ledger_check_point point,
		                    std::int64_t cause, client_session* entering = nullptr);
		// Enforce: the holder's stack set to `target`; false when this holder cannot be set (a letter), which adopts.
		[[nodiscard]] bool enforce_stack(write_unit& unit, const ledger_key& key, std::int64_t target,
		                                 client_session* entering);
		[[nodiscard]] bool enforce_bag_stack(write_unit& unit, client_session* session, int item_id, std::int64_t target);
		[[nodiscard]] bool enforce_ground_stack(write_unit& unit, std::uint32_t instance_id, std::int64_t target);
		[[nodiscard]] bool enforce_buyback_stack(write_unit& unit, std::int64_t row_id, std::int64_t target);
		[[nodiscard]] bool enforce_treasury_stack(write_unit& unit, std::int64_t faction, std::int64_t target);
		// The posting itself, with no settle mark (a correction's own adjustment).
		void ledger_apply(write_unit& unit, ledger_account from, ledger_account to, int item_id, std::int64_t quantity);
		// An opening or a load: what the database held against what the holder holds, per type. A missing balance opens
		// silently only where ledger_opens_silently says the world itself has not opened it (HB-0893); any other
		// difference is a world-entry correction.
		void open_ledger_holder(write_unit& unit, ledger_account account,
		                        const std::map<std::int64_t, std::int64_t>& actual, client_session* entering = nullptr);
		// World entry: the bag and the buy-back pool against their balances, into `fixups`.
		// HB-0889: a bag balance written before `created_at` (the character's) is a reused id's, burned to sink 12.
		void check_entry_ledger(client_session& session, const std::vector<stored_balance>& balances,
		                        write_unit& fixups,
		                        std::optional<std::int64_t> created_at = std::nullopt);
		// A letter this run never held arrives (an expiry return read from the table): the mirror takes its rows as
		// they stand, since nothing in memory could have moved them.
		void ledger_adopt_letter(const mail_letter_record& letter);
		// A character left: its bag, buy-back rows and letters leave the mirror once every unit queued for it before a
		// barrier has landed or been refused (so a refusal still undoes them), and no re-write of theirs is waiting.
		// A re-entry first cancels it: the entry reloads the bag and the pool from the table.
		void ledger_forget_session(const client_session& session);
		void arm_ledger_forget(std::int64_t character_id);
		void finish_ledger_forget(std::int64_t character_id, std::uint64_t barrier_serial);
		// One letter not already known this run against its balances, into `unit`.
		void open_letter_ledger(write_unit& unit, client_session& session, const mail_letter_record& letter,
		                        const std::vector<stored_balance>& balances);
		// A take refused because the letter's balances were never read: read them again (one read per letter).
		void reread_letter_ledger(std::int64_t character_id, std::int64_t letter_id);
		void finish_letter_ledger_read(std::int64_t character_id, std::int64_t letter_id,
		                               const std::optional<std::vector<stored_balance>>& balances);
		// The inbox loaded: each letter not already known this run against its balances.
		void check_letter_ledger(client_session& session, const std::vector<stored_balance>& balances);
		// Boot: S6, then every ground pile, treasury, source and sink balance, every holder of a joining type opened and
		// every row of a type made whole recorded, all in one unit with the S6 change.
		[[nodiscard]] bool load_stack_ledger(hb::shared::db::database& player, hb::shared::db::database& gamedata);
		// --- S6 (world_runtime_ledger_open.cpp): the only code that knows stack_ledger_types ---
		// The boot itself over any row source (the self-test drives it over a memory_row_store).
		[[nodiscard]] bool boot_stack_ledger(row_source& source);
		// The catalog's stackable types against the table, into `boot`: new and unstamped types join
		// (m_ledger_joined), types made whole leave (m_whole_since_boot; a type with no definition only leaves S6).
		[[nodiscard]] bool sync_ledger_types(row_source& source, write_unit& boot);
		// HB-0893: each database holder named set to what it holds (source 1 up, sink 13 down), into `unit`; `why` for
		// the one warning line.
		void open_joining_holders(write_unit& unit, const joining_holdings& holdings, std::string_view why);
		// A holder opened by the world: `balance` brought to `held` from source 1, or down to sink 13.
		void settle_opening(write_unit& unit, const ledger_key& key, std::int64_t balance, std::int64_t held);
		// HB-0892: each row of a type made whole at this boot gets its provenance, and a stack of it one row a unit
		// where it stands while there is room (a letter's attachments, the bag snapshot's bound), the rest in system
		// letters of at most max_mail_attachments.
		void record_turned_whole_rows(write_unit& unit, const turned_whole_read& read);
		// HB-0898: each plain row of a type joining the ledger (bag, buy-back, ground) unlinked and its provenance
		// folded (holder_kind 6), in the boot unit; affixed copies stay whole.
		void fold_joining_rows(write_unit& unit, const joining_links& links);
		// The boot unit refused: this run opens the joining types and adopts the types made whole lazily (logged).
		void arm_boot_fallback(write_unit& boot);
		// A missing balance opens silently: a pile or treasury of a type joining at this boot, or any holder of a type
		// whose boot opening was refused. Never from a row's own timestamp.
		[[nodiscard]] bool ledger_opens_silently(ledger_account account, int item_id) const;
		// HB-0892: a whole row with no provenance (or extra units) of this type is adopted, not quarantined: only a
		// type made whole by a boot whose unit was refused.
		[[nodiscard]] bool whole_adoptable(int item_id) const;
		// --- HB-0889 the audit and the orphan sweep (world_runtime_ledger_audit.cpp; contract sect. 4.10) ---
		// The audit's read in flight, if any.
		enum class ledger_audit_job
		{
			none,
			types,
			type,
			orphans,
		};
		// Once per loop pass: starts a cycle when it is due (the first pass after boot, then every ledger.audit_minutes)
		// and queues its next read once the last one completed. Reads run on the worker; the tick only folds them.
		void step_ledger_audit();
		// The read now queued: its serial, which its completion must carry to count.
		[[nodiscard]] std::uint64_t start_ledger_audit_job(ledger_audit_job job, std::int64_t item_id = 0);
		// The completion of the read in flight; false for a stale one (given up on, or from another cycle).
		[[nodiscard]] bool end_ledger_audit_job(std::uint64_t serial);
		// A read in flight past ledger_audit_job_timeout_seconds: given up on, as a failed read.
		void expire_ledger_audit_job();
		void enqueue_ledger_audit_types();
		void enqueue_ledger_audit_type(std::int64_t item_id);
		void enqueue_ledger_orphan_sweep(ledger_holder kind);
		void finish_ledger_audit_types(std::uint64_t serial, const std::optional<std::vector<std::int64_t>>& types);
		// A read that overlapped a refused ledger write (the counter moved since `refusals_at_enqueue`) is read again.
		void finish_ledger_audit_type(std::uint64_t serial, std::int64_t item_id, std::uint64_t refusals_at_enqueue,
		                              const std::optional<ledger_audit_finding>& finding);
		// A type read failed or was discarded: read again after the back-off, up to ledger_audit_type_tries_max a cycle.
		void retry_ledger_audit_type(std::int64_t item_id);
		// The type list failed: read again the same way; past the tries this cycle only sweeps.
		void retry_ledger_audit_types();
		// A drift's record and the world counter raised to close it (sink 15 above 0, source 17 below); ledger-only.
		void post_ledger_drift(const ledger_audit_finding& finding);
		// Ground piles and treasuries: a balance whose pile or treasury the world no longer has, burned on the tick.
		void sweep_held_orphans();
		// A database-checked kind: the read's orphans and reused-id balances burned, skipping any holder loaded at the
		// enqueue or now and, for a bag, any character with a preload reserved or a unit queued since the enqueue
		// (`writes_at_enqueue`, m_write_serial then): its entry read the same rows and burns them itself. The burn counts
		// as the write of each character it burns from, so a preload queued before it reads again (answer_preload).
		void finish_ledger_orphan_sweep(std::uint64_t serial, ledger_holder kind,
		                                const std::set<std::int64_t>& loaded_at_enqueue, std::uint64_t writes_at_enqueue,
		                                const std::optional<ledger_orphan_read>& read);
		// Whether the sweep leaves a holder alone (see finish_ledger_orphan_sweep).
		[[nodiscard]] bool ledger_sweep_skips(ledger_account account, const std::set<std::int64_t>& loaded_at_enqueue,
		                                      std::uint64_t writes_at_enqueue) const;
		// Every balance of one gone holder to sink 12, into `unit`.
		void burn_orphan_holder(write_unit& unit, ledger_account account);
		// A holder's balances (as the mirror now holds `balances`) written before it was created, to sink 12: a reused
		// id's. Logged once per holder. Whether anything was burned.
		bool burn_predating_balances(write_unit& unit, const std::vector<stored_balance>& balances, ledger_account holder,
		                             std::int64_t created_at);
		// HB-0890: after a unit enqueued with serial `serial`, a barrier behind it forgets each character's write entry
		// still at that serial (forget_character_writes): every barrier queued before the unit has been answered by then.
		void prune_character_writes(std::vector<std::int64_t> characters, std::uint64_t serial);
		void forget_character_writes(const std::vector<std::int64_t>& characters, std::uint64_t serial);
		// HB-0890: a refused entry opening marks the holder keys it posted to untrusted (m_ledger_untrusted).
		void distrust_on_refusal(write_unit& unit);
		// HB-0890: the account's entry-load generation (m_ledger_load_generations); 0 when none.
		[[nodiscard]] std::uint64_t ledger_load_generation(ledger_account account) const;
		// balance_predates_holder with the type's S6 opening.
		[[nodiscard]] bool ledger_balance_predates(const stored_balance& balance, std::int64_t created_at) const;
		// The first type opening (S6); the largest time when none is known.
		[[nodiscard]] std::int64_t ledger_earliest_opening() const;
		void end_ledger_audit_cycle();
		// Boot: new ground ids start past every pile id a balance names, so a new pile never takes an orphan's id.
		void raise_ground_ids_past_balances();

		// --- persistent ground fields (.claude/design/plans/completed/ground_fields.md) ---

		// The one way a field reaches the ground: lays the row's shape through the per-cell gates and streams the
		// survivors. Returns the cells placed; 0 is not an error and sends no notice (ground_fields.md 9).
		std::size_t place_ground_field(client_session& caster, const spell_definition& spell,
		                               const spell_outcome_def& outcome, int aim_x, int aim_y,
		                               std::uint32_t cast_id, double now, std::string& note);
		// The second periodic sweep, right after tick_status_effects (the call-site order matters): ticks due cells,
		// then reaps expired ones. Kept apart, since it walks hazard cells rather than afflicted entities.
		void tick_ground_fields(double now);
		// Drops every field whose last cell is gone; placement and the tick's reap both end with it.
		void erase_empty_ground_fields();
		// One cell's tick: the field's whole payload set at this cell as if it were the aim. Occupancy is binary
		// here - a deliberate divergence from the beat's graze (see the definition).
		void apply_field_cell_tick(const ground_field& field, const ground_field_cell& cell, double now);
		// apply_field_cell_tick's per-kind resolvers: the field mirror of apply_spell_beat's, with a nullable
		// caster and the tick's own victim notes.
		void resolve_field_damage_outcome(const ground_field& field, client_session* caster,
		                                  client_session* victim_player, npc* victim_npc,
		                                  std::uint32_t victim_id, bool direct, const std::string& label,
		                                  const spell_outcome_def& outcome, bool resisted, double now,
		                                  std::string& victim_notes, int& notes_kept, int& notes_dropped);
		void resolve_field_heal_outcome(const ground_field& field, client_session* caster,
		                                client_session* victim_player, npc* victim_npc,
		                                std::uint32_t victim_id, bool direct, const std::string& label,
		                                const spell_outcome_def& outcome, bool resisted, double now,
		                                std::string& victim_notes, int& notes_kept, int& notes_dropped);
		void resolve_field_apply_status_outcome(const ground_field& field, client_session* caster,
		                                        client_session* victim_player, npc* victim_npc,
		                                        std::uint32_t victim_id, bool direct, const std::string& label,
		                                        const spell_outcome_def& outcome, bool resisted, double now,
		                                        std::string& victim_notes, int& notes_kept, int& notes_dropped);
		void resolve_field_remove_status_outcome(const ground_field& field, client_session* victim_player,
		                                         npc* victim_npc, std::uint32_t victim_id, bool direct,
		                                         const std::string& label, const spell_outcome_def& outcome,
		                                         bool resisted, double now, std::string& victim_notes,
		                                         int& notes_kept, int& notes_dropped);
		void resolve_field_restore_pool_outcome(const ground_field& field, client_session* caster,
		                                        client_session* victim_player, npc* victim_npc,
		                                        std::uint32_t victim_id, bool direct, const std::string& label,
		                                        const spell_outcome_def& outcome, bool resisted, double now,
		                                        std::string& victim_notes, int& notes_kept, int& notes_dropped);
		void resolve_field_drain_pool_outcome(const ground_field& field, client_session* victim_player,
		                                      npc* victim_npc, std::uint32_t victim_id, bool direct,
		                                      const std::string& label, const spell_outcome_def& outcome,
		                                      bool resisted, std::string& victim_notes, int& notes_kept,
		                                      int& notes_dropped);
		// Reconciles one observer's field-cell interest set against its AOI (vanished as left_area), called where
		// stream_ground_items is: after a step, on enter, and for every observer when a field is placed.
		void stream_ground_fields(client_session& observer);
		// Builds one live cell's appeared message (the one place its wire shape is filled). Not const: it sends
		// caster_id 0 once the caster's session is gone, and find_session is non-const.
		[[nodiscard]] hb::shared::net::ground_field_appeared make_ground_field_appeared(
			const ground_field& field, const ground_field_cell& cell, double now);
		// Tell every observer that already knows this cell that it is gone, and forget it from their sets.
		// `reason` is hb::shared::game::field_vanish_reason - it decides whether the client plays the outro.
		void broadcast_ground_field_vanished(std::uint32_t cell_id, hb::shared::game::field_vanish_reason reason);
		// The field a cell belongs to, or nullptr. Looked up fresh at every tick rather than held, for the
		// reason advance_pending_casts looks its caster up fresh: the vectors are reallocated by placements.
		[[nodiscard]] const ground_field* find_ground_field(std::uint32_t field_id) const;

		// collect_field_cell_offsets' two shapes, and the centring and clamp they share.
		static void collect_rect_field_offsets(int width, int height,
		                                       std::vector<hb::shared::game::tile_coord>& offsets, bool& truncated);
		static void collect_wall_field_offsets(int width, hb::shared::game::direction facing,
		                                       std::vector<hb::shared::game::tile_coord>& offsets, bool& truncated);
		[[nodiscard]] static int field_low_offset(int count);
		[[nodiscard]] static int field_high_offset(int count);
		static void push_field_offset(int dx, int dy, std::vector<hb::shared::game::tile_coord>& offsets,
		                              bool& truncated);

	public:
		// A field's shape as tile offsets from the aim, capped at max_field_cells (`truncated` says so). `facing`
		// is caster-to-aim, as the client draws it (effects/staged.md:117-120), so drawn and damaged tiles agree.
		static void collect_field_cell_offsets(ground_field_shape shape, int width, int height,
		                                       hb::shared::game::direction facing,
		                                       std::vector<hb::shared::game::tile_coord>& offsets,
		                                       bool& truncated);

		// Does this spell leave a hazard? Asked of the outcome kind, never a spell list, so a new field spell
		// inherits the safe-mode gate (release gate 7b). Pure for the self-test.
		[[nodiscard]] static bool spell_places_a_field(const spell_definition& spell);

		// The no-damage-zone gate (spells.md 4.57): refuse an OFFENSIVE spell where the zone forbids damage unless
		// its authored castable_in_no_damage_zone exempts it. It asks what the spell is for, not what it does.
		[[nodiscard]] static bool zone_refuses_spell(int category, bool zone_forbids,
		                                             bool castable_in_no_damage_zone);
		// zone_refuses_spell at the caster's own tile and map: the item-cast paths' one zone rule (HB-0630).
		[[nodiscard]] bool zone_refuses_cast_here(const client_session& session, const spell_definition& spell) const;

		// Who a field tick may strike (user rule, 2026-09-07): its own caster always, safe mode or not; anyone
		// else by `permission`, which callers pass as allowed for the caster (decided by character id).
		[[nodiscard]] static bool field_tick_may_strike(bool offensive, bool safe_attack, bool force_held,
		                                                bool can_target_friendly, bool victim_is_caster,
		                                                hb::shared::game::attack_permission permission);
		// Whether a player's offensive spell may strike a victim of this permission (HB-0427), every spell gate's one
		// rule: a Ctrl-gated target needs can_target_friendly; in safe mode only a NEUTRAL one, and only with Ctrl;
		// with safe mode off, Ctrl is not asked (user, 2026-10-11).
		[[nodiscard]] static bool spell_may_strike(hb::shared::game::attack_permission permission, bool safe_attack,
		                                           bool force_held, bool can_target_friendly);

	private:
		// Count the bag-located item ROWS a session owns (drives the pickup panel-slot fan-out; equipped/storage
		// excluded). NOT the limit's metric - see bag_slots_used.
		[[nodiscard]] static int bag_item_count(const client_session& session);

		// --- the bag limit (HB-0282; user rulings, 2026-10-01): items.inventory_max counts SLOTS ---
		// The most one row of this item holds: max_stack, or unlimited_stack_cap for -1.
		[[nodiscard]] static int stack_cap(const item_definition& def);
		// Slots one row takes: none for currency, else one per max_stack of quantity (a legacy over-max row
		// counts each). An unknown definition counts one.
		[[nodiscard]] static int row_slots(const item_definition* def, int quantity);
		// Slots a character holds: bag rows and WORN rows, so taking gear off never pushes a bag over. Storage
		// and currency rows take none.
		[[nodiscard]] int bag_slots_used(const client_session& session) const;
		// May a bag at or over its limit still fill a stack it already holds? A top-up takes no new slot.
		// PM assumption, unconfirmed by the user: yes. To refuse while over: `return slots_used <= slot_limit;`.
		[[nodiscard]] static bool bag_tops_up_at(int slots_used, int slot_limit);
		// The most slots anything may fill, past the limit included (user, 2026-10-14): 1.5x the limit (the limit
		// plus a 1/bag_ceiling_headroom_divisor share), at least bag_ceiling_floor, never past the wire's bound.
		[[nodiscard]] int bag_slot_ceiling() const;
		// THE GATE for any grant allowed past the limit (a soulbound return, a quest reward that must land): the
		// slots it may still fill under the ceiling. Used by plan_starter_items; bag_intake_of stops at the limit.
		[[nodiscard]] int slots_under_ceiling(const client_session& session) const;
		// Rows the snapshot can still carry (currency and storage included): what a new row needs, whatever slots say.
		[[nodiscard]] static int rows_free(const client_session& session);
		static constexpr int bag_ceiling_headroom_divisor = 2; // headroom = limit / 2, so the ceiling is 1.5x
		static constexpr int bag_ceiling_floor = 200;
		// What the bag does with `quantity` of one item coming in.
		struct bag_intake
		{
			int accepted = 0;     // units the bag takes: the one stack held, else one new stack or one row per unit
			int topped_up = 0;    // of those, the units that go into the stack already held
			int slots = 0;        // slots the accepted units take
			int slots_wanted = 0; // new slots the item would take: 0 beside its stack, else 1 (or one per unit)
		};
		// The one rule every way into the bag asks (pickup, both spell grants, shop buy, buy-back). A stacking item
		// is ONE bag stack per item id (HB-0376): it takes the held stack's room and never a second stack. An
		// `affixed` grant (HB-0840) is at most 1 unit, in a new row.
		[[nodiscard]] bag_intake bag_intake_of(const client_session& session, const item_definition& def,
		                                       int quantity, bool affixed = false) const;
		// The bag stack of this item id (the first, should legacy data hold two), or nullptr.
		[[nodiscard]] static const hb::shared::net::inventory_item* bag_stack_of(const client_session& session,
		                                                                        int item_id);
		// What the caster's own create_item outcomes need of the bag: the new slots, and whether every item fits
		// whole (bag_intake_of, as the resolve asks). Quantities sum per item; a roll group counts as its member
		// that fits worst beside the rest.
		struct self_grant_need
		{
			int slots_wanted = 0;
			bool fits_whole = true;
			bool unique_room = true; // HB-0843: no grant passes an owned uniqueness group
		};
		[[nodiscard]] self_grant_need self_grant_need_of(const client_session& session,
		                                                 const spell_definition& spell) const;
		// After the limit is lowered: one line per entered character now over it, and the count.
		void log_bags_over_limit() const;
		// HB-0536: at the inbox load, the newest bag rows past the 1.5x ceiling go to system letters of at most
		// max_mail_attachments rows each; one atomic unit a letter. Returns the letters written.
		std::size_t mail_bag_overflow(client_session& session);
		// Mails bag rows to their own character as system letters of at most max_mail_attachments rows each, one
		// atomic unit a letter (uiids, affixes and use counts kept; a refusal returns the rows to the bag). The caller
		// picked rows that may travel and are not held for a verdict. Returns the letters written.
		std::size_t mail_bag_rows_home(client_session& session, const std::vector<hb::shared::net::inventory_item>& leaving,
		                               std::string_view subject, std::string_view body);
		struct bag_overflow_undo
		{
			std::int64_t character_id = 0;
			std::int64_t letter_id = 0;
			std::vector<mail_attachment> items; // the bag rows as they left, with their use counts
		};
		// The letter never landed: it leaves the inbox and its rows come back into the bag.
		void revert_bag_overflow(const bag_overflow_undo& undo);
		static constexpr std::string_view unit_bag_overflow = "bag overflow";
		static constexpr std::string_view bag_overflow_body =
			"Your bag held more than it has room for. These are the newest of what it held.";

		// Where a newly minted stack lands in the bag panel: fanned near the chest's middle, on top. One function
		// for both ways an item is minted (pickup and every grant), which used to carry copies.
		struct bag_slot
		{
			int x = 0;
			int y = 0;
			int z = 1; // 1 rather than 0: an empty bag's first item still sits above the panel background
		};
		[[nodiscard]] static bag_slot next_bag_slot(const client_session& session);

		// --- creature population (npc simulation) ---
		// Builds the population at boot: resumes gamedata spawned_creatures, then tops each spawn up to its limit.
		void spawn_npcs(hb::shared::db::database& gamedata);

		// --- the boot placement (HB-0268; user, 2026-10-01) ---
		// A saved creature is spawned again at boot: a fresh roll inside its spawner's area, by a new spawn's rules.
		enum class boot_tile_source : std::uint8_t
		{
			rolled,   // pick_spawn_tile found it a tile: the rectangle, else the anchor, else the rings around it
			saved,    // nothing free there, or its map is not loaded: the tile its row holds
			left_out, // that tile is held too: not placed this boot, its row kept for the next
		};
		struct boot_tile
		{
			boot_tile_source source = boot_tile_source::left_out;
			hb::shared::game::tile_coord tile;
		};
		[[nodiscard]] boot_tile pick_boot_tile(const creature_spawn_def& spawn, const hb::shared::game::map_data* map,
		                                       hb::shared::game::tile_coord saved);
		// What a spawned_creatures row keeps of an instance.
		struct saved_creature
		{
			std::uint32_t ucid = 0;
			int max_hp = 0;
			int current_hp = 0;
			int max_mp = 0;
			int current_mp = 0;
			int dodge = 0;
			hb::shared::game::tile_coord tile;
			int direction = 0;
		};
		// Puts a saved creature into the world on `tile`, which becomes its spawn point: ucid, rolled stats and
		// pools as saved, a pinned spawn facing applied. Its row is stale where the tile or facing moved, so it
		// joins its map's next save step.
		npc& resume_creature(const saved_creature& row, const creature_spawn_def& spawn, const creature_template& tmpl,
		                     hb::shared::game::tile_coord tile, double now);
		// What the boot placement did, for the population line.
		struct boot_placement_report
		{
			std::size_t rolled = 0;
			std::size_t kept_saved_tile = 0;
			std::size_t left_out = 0;
			std::size_t rows_stale = 0; // placed creatures whose row no longer matches: the save cycle writes them
			double pick_seconds = 0.0;  // the tile rolls alone
		};
		static void count_boot_tile(boot_placement_report& report, boot_tile_source source);
		// --- random spawns (HB-0391): map-bound, never persisted ---
		// A weight-proportional roll among the rule's members.
		[[nodiscard]] const random_spawn_member& pick_random_member(const random_spawn_rule& rule);
		// One leader, with followers of its kind beside it, while the map's cap has room; the ids placed, empty
		// when the cap is full or no tile fitted. Neither streamed nor activated: the caller decides.
		std::vector<std::uint32_t> spawn_random_group(const random_spawn_rule& rule,
		                                              const hb::shared::game::map_data& map, double now);
		std::uint32_t add_random_creature(const random_spawn_rule& rule, const creature_template& tmpl,
		                                  hb::shared::game::tile_coord tile, double now);
		// Walkable, unoccupied, no teleport, and at least min_player_distance_tiles from every living player.
		[[nodiscard]] bool random_spawn_tile_usable(const random_spawn_rule& rule, const hb::shared::game::map_data& map,
		                                            int x, int y) const;
		// A usable tile anywhere on the map, or nullopt once random_spawn_tile_attempts rolls missed.
		[[nodiscard]] std::optional<hb::shared::game::tile_coord> pick_random_spawn_tile(
			const random_spawn_rule& rule, const hb::shared::game::map_data& map);
		// Up to `count` usable tiles beside the leader, nearest ring first, each picked at random within its ring.
		[[nodiscard]] std::vector<hb::shared::game::tile_coord> pick_follower_tiles(
			const random_spawn_rule& rule, const hb::shared::game::map_data& map, hb::shared::game::tile_coord lead,
			int count);
		// The map's living random spawns, followers included.
		[[nodiscard]] int random_alive_on(std::int64_t map_id) const;
		// The map's living non-player creatures of every kind: fixed, random, followers, summons, scripted (HB-0416).
		[[nodiscard]] int creatures_on(std::int64_t map_id) const;
		// How many more creatures the map takes before its creature_limit (never below 0).
		[[nodiscard]] int map_room(std::int64_t map_id) const;
		// One body more or fewer on its map's head count, its spawn's head count, or its map's random count; a summon
		// counts on its map only.
		void count_alive(const npc& subject, int change);
		// Sets the template-derived fields on a fresh npc, entity faction and keeper flag included, shared by the
		// fresh roll and the persisted resume so the two cannot drift (a missed faction mirror was a bug).
		static void init_npc_from_template(npc& instance, const creature_template& tmpl,
		                                   const creature_spawn_def& spawn, int min_sight_range_tiles);
		// Every field an instance copies from its template, the one list spawn, resume and a live reload share. A
		// summon keeps its summoner's faction. An aggressive creature's aggro radius is its sight_range, never
		// below min_sight_range_tiles (combat.creature_min_sight_range_tiles); authored data is not changed.
		static void apply_creature_template(npc& instance, const creature_template& tmpl, int min_sight_range_tiles);
		// What a content reload did to one live creature (HB-0253).
		struct creature_refresh
		{
			// A field entity_appeared carries moved (display, swing speed, faction, keeper flag): observers must be
			// shown the creature again.
			bool reannounce = false;
			// Its rolled maximum left the template's new range, so the pool was clamped.
			bool vitals_clamped = false;
		};
		// A live creature takes its template's new values: everything apply_creature_template copies, and the
		// rolled max HP / MP / defense pulled into the new ranges with the current pools kept, clamped to the maximum.
		static creature_refresh refresh_creature(npc& instance, const creature_template& tmpl,
		                                         int min_sight_range_tiles);
		// A held item takes its definition's new maximum durability: the current value is kept, clamped; an item
		// that was indestructible starts full. True when the wire copy changed.
		[[nodiscard]] static bool refresh_item_durability(hb::shared::net::inventory_item& item,
		                                                  int max_durability);
		// Rolls one creature instance from a spawn + template at (x, y): rolled-once stats via the shared rng,
		// a fresh ucid, standing and facing south. Does NOT persist or enlist it. Every new creature ends at
		// on_creature_rolled, still a local value: where modifier selection runs (plan creature_scripting 2c).
		[[nodiscard]] npc roll_creature(const creature_spawn_def& spawn, const creature_template& tmpl, int x,
		                                int y, spawn_kind kind = spawn_kind::placed);
		// The boot's top-up of one spawn to its limit with fresh rolls, their rows appended to `rows`; the count.
		std::size_t top_up_spawn(const creature_spawn_def& spawn, const hb::shared::game::map_data& map,
		                         write_unit& rows, double now);
		// A passable, unoccupied tile inside a spawn's rectangle: a few random attempts, then a uniform pick among
		// the rectangle's usable tiles (HB-0279: a walled dungeon rectangle misses often), then the anchor, then
		// the rings around it. nullopt only when none of them has a usable tile.
		[[nodiscard]] std::optional<hb::shared::game::tile_coord> pick_spawn_tile(
			const creature_spawn_def& spawn, const hb::shared::game::map_data& map);
		// One tile picked uniformly among the usable tiles of (x, y, width, height) clipped to the map: one count
		// pass, one roll, one pass to the picked tile. nullopt when the rectangle has none.
		[[nodiscard]] std::optional<hb::shared::game::tile_coord> pick_usable_tile_in(
			const hb::shared::game::map_data& map, std::int64_t map_id, int origin_x, int origin_y, int width,
			int height);
		// The columns of its row the world save keeps current.
		[[nodiscard]] static creature_save_image save_image_of(const npc& instance);
		// The gamedata.spawned_creatures row as the boot population and the world save write it: every column.
		[[nodiscard]] static const row_shape& creature_row_shape();
		// Queues the sky's checkpoint, when anything moved since the last one.
		void enqueue_sky_checkpoint();
		// A refused checkpoint counts as unwritten, and the maps hb_world no longer holds leave the next one.
		void on_sky_checkpoint_refused();
		// HB-0905: queues the snow rows that changed past their per-map throttle (`all`: every changed row, shutdown).
		void enqueue_snow_save(bool all);
		// Reads which maps hb_world still holds; the sky and the snow drop the rest from their saves.
		void enqueue_sky_map_check();
		// An instance's whole row in that shape's order, its mutable columns as `image` holds them.
		[[nodiscard]] static hb::shared::db::value_row creature_row(const npc& instance,
		                                                            const creature_save_image& image);
		// A freshly rolled instance's gamedata.spawned_creatures insert, keyed by its ucid so a replay is safe;
		// records the image as saved. The caller enqueues it (the boot bulk unit, or a respawn's own).
		[[nodiscard]] static write_op take_creature_insert(npc& instance, double now);
		// Rolls + persists + enlists one fresh instance for a spawn at a picked tile (the respawn body).
		// Returns a pointer to the new live npc, or nullptr if none could be placed.
		[[nodiscard]] npc* spawn_one(const creature_spawn_def& spawn, const hb::shared::game::map_data& map);
		// Refills each spawn under its cap on a map that respawns (map_respawns): a per-spawn timer counts down its
		// jittered respawn delay, then one fresh instance is rolled, activated and streamed.
		void respawn_creatures(double now);
		// One spawn's share of that pass; `map_has_player` says whether an entered player stands on its map.
		void respawn_spawn(const creature_spawn_def& spawn, double now, bool map_has_player);
		// One map's random spawn rule's share: one group per countdown while under its cap.
		void respawn_random(const random_spawn_rule& rule, double now, bool map_has_player);
		// The countdown both kinds share: true when it ran out and one roll is due now (the timer is then cleared).
		template <typename key_type>
		bool countdown_ran_out(std::unordered_map<key_type, double>& timers, key_type key, bool under_cap, int delay_ms,
		                       double now);
		// A just-rolled creature: active for its window, and shown to every observer in range.
		void show_fresh_creature(npc& fresh, double now, bool map_has_player);
		// HB-0390 (user, 2026-10-07): a map respawns while a player is on it, and inside its boot round's window.
		[[nodiscard]] bool map_respawns(std::int64_t map_id, bool map_has_player, double now) const;
		// The end of that map's boot round window, or 0 when it has none.
		[[nodiscard]] double boot_window_end_of(std::int64_t map_id, double now) const;
		// The maps an entered player stands on, alive or dead.
		[[nodiscard]] std::unordered_set<std::int64_t> player_maps() const;
		// A fresh spawn simulates for creatures.spawn_active_seconds, seen or not; one born on a map with no player
		// (the boot window) gets no time past the window's end.
		void activate_fresh_spawn(npc& fresh, double now, bool map_has_player);
		// Awake until `until`, seen or not; past it the sleep rules apply as to any creature.
		void activate_creature(npc& subject, double now, double until);
		// HB-0390 (user, 2026-10-07): every map respawns and every creature placed at boot simulates until its boot
		// window closes; then an unseen one freezes. HB-0647 (user, 2026-10-19): woken in rounds - default and the
		// two homes, the other town maps, then the rest by map id in creature-budget groups - each with a full window.
		void open_boot_window(double now);
		// Splits the maps into boot rounds from `now`, boot_round_interval_seconds() apart.
		void plan_boot_rounds(double now);
		// Starts every boot round due by `now`: its maps' live creatures wake until its own window ends.
		void wake_boot_rounds(double now);
		// Times the boot window's sim ticks and, once, the seconds after it; one log line when that is done.
		void note_boot_window_tick(double now, double sim_seconds);
		// The shutdown save: one unit overwriting the row of every live persisted creature the save gate passes,
		// whole rows of one shape, which the writer sends as multi-row upserts. Returns the number of rows queued.
		[[nodiscard]] std::size_t save_all_creatures(double now);

		// --- creature activity and the map save cycle (HB-0248, HB-0249) ---
		// What one map's save step looked at and queued.
		struct creature_save_step
		{
			std::size_t examined = 0; // creatures the step touched
			std::size_t changed = 0;  // of those, the ones whose image differed from their row
			std::size_t written = 0;  // rows queued
		};
		// The live creature with an id, or nullptr; how a save step reaches the creatures it was handed.
		using npc_lookup = std::function<npc*(std::uint32_t)>;
		// Enlists a rolled or resumed instance: the list, its id slot, its map's roster and its spawn's head count;
		// its mana clock starts, and it passes on_creature_spawned with its kind.
		npc& add_npc(npc instance, double now, spawn_kind kind = spawn_kind::placed);
		// Drops a reaped instance from the list and every index, past creature_despawned with its reason.
		void remove_npc(std::uint32_t object_id,
		                scripts::despawn_reason reason = scripts::despawn_reason::corpse_reaped);
		// Takes a creature out for good: vanished for every observer, its saved row removed, then remove_npc.
		void retire_creature(std::uint32_t id, scripts::despawn_reason reason);
		// Wakes a creature a player came near, or one that was struck, afflicted or hunted.
		void wake_creature(npc& subject, double now, scripts::wake_cause cause);
		// A creature starting to simulate: its first decision staggered and its regen clock restarted, then
		// creature_woke with its cause.
		void start_awake(npc& subject, double now, scripts::wake_cause cause);
		// Wakes every sleeping creature inside the activation radius of a player who stepped or arrived.
		void wake_creatures_near(const client_session& session, double now);
		// The sleeping, live creatures inside the activation radius of a player, in roster order (HB-0269).
		[[nodiscard]] std::vector<std::uint32_t> sleepers_near(const client_session& session) const;
		// Puts the tick's sleep candidates to sleep: each is saved once through the gate, then stops simulating.
		void sleep_settled_creatures(double now);
		// Lays a live summon down dead on the spot (HB-0412): observers see it die, it counts for nothing, and the
		// reaping despawns it with `reason`. Not a kill: no death spell, no experience, no loot, no kill credit.
		void dismiss_summon(npc& summon, scripts::despawn_reason reason, double now);
		// What is left of a summon's lifetime in ms, clamped at 0; 0 for an endless one (HB-0430).
		[[nodiscard]] static std::uint32_t summon_remaining_ms(const npc& summon, double now);
		// Every live summon of a character dismissed so, as its summoner leaves the world.
		void dismiss_summons_of(std::int64_t owner_character_id, scripts::despawn_reason reason, double now);
		// A summon goes where its owner goes: each one left on another map lands beside them.
		void bring_summons(const client_session& owner, double now);
		// Whether a live summon of this character stands on another map than its owner now does.
		[[nodiscard]] static bool summon_left_behind(const npc& summon, std::int64_t owner_character_id,
		                                             std::int64_t owner_map_id);
		// Lands a summon at heel on (x, y) of its owner's map: rosters, tile and a clean follow state.
		static void move_summon_to_owner(creature_activity& activity, npc& summon, std::int64_t map_id, int x, int y,
		                                 double now);
		// Every creature the gate passes, as the shutdown save's one unit.
		[[nodiscard]] static write_unit take_all_creature_saves(std::vector<npc>& population, double now, bool force);
		// THE ONE SAVE GATE, for the sleep save, the map step and shutdown alike: the creature's row when its image
		// differs from the one its row holds (or `force`), recorded as saved. nullopt for a corpse or a summon.
		[[nodiscard]] static std::optional<write_op> take_creature_save(npc& instance, double now, bool force);
		// One map's save step: looks only at the creatures awake since its last step (the whole roster when
		// resave_all), queues the changed ones as the map's own unit, and keeps those still awake listed.
		static creature_save_step save_map_creatures(creature_activity& activity, std::int64_t map_id,
		                                              const npc_lookup& find, persistence_worker& persistence,
		                                              double now, bool resave_all);
		// The save cycle on the loop: at most one map's step per pass, and the cycle's line when it wraps.
		void step_creature_saves(double now);
		// Passive regen for every entered player: HP (living only), MP, and SP outside the post-run pause, each
		// through regen_pool; a gain streams its bar and costs hunger.
		void regen_players(double now);
		// One pool's regen slots on a player: what it holds, its ceiling, its config and its clock.
		struct regen_slot
		{
			int* current = nullptr;
			int maximum = 0;
			const regen_config* config = nullptr;
			client_session::regen_clock* clock = nullptr;
		};
		// The slots of hp, mp or sp; `none` has none (every pointer null).
		[[nodiscard]] regen_slot regen_slot_of(client_session& session, hb::shared::game::stat_pool pool);
		// Ticks one of a player's passive-regen pools (the player and the pool are the regen hook's inputs, HB-0395):
		// every interval_ms it restores a rolled share of the pool's max (HB-0853), the fraction carried to the next
		// tick. Returns whether the pool gained, so the caller streams it.
		[[nodiscard]] bool regen_pool(client_session& session, hb::shared::game::stat_pool pool, double now);
		// HB-0853, pure: seconds to refill from empty at a Spirit ramp (0 = Spirit 10, 1 = the cap), straight-line
		// between the two authored times.
		[[nodiscard]] static double regen_full_seconds(const regen_config& config, double spirit_ramp);
		// The average share of max one tick restores: interval over the refill time, at most the whole pool.
		[[nodiscard]] static double regen_average_share(const regen_config& config, double spirit_ramp);
		// One tick's share: uniform in average x (1 -/+ variety); unit_roll in [0, 1] picks the spot.
		[[nodiscard]] static double regen_rolled_share(const regen_config& config, double spirit_ramp, double unit_roll);
		// Points of a tick: max x share x (1 + recovery / 100).
		[[nodiscard]] static double regen_tick_points(int max_pool, double share, double recovery_percent);
		// Adds points to a carry and returns the whole points now owed, leaving the fraction in the carry.
		[[nodiscard]] static int regen_take_whole_points(double& carry, double points);
		// The worn recovery bonus of a pool, in percent. the sum of the worn recovery pieces (HB-0846); 0 for a pool with none.
		[[nodiscard]] double recovery_percent_of(client_session& session, hb::shared::game::stat_pool pool);
		// HB-0852: puts a player in combat for combat.regen.hp.combat_pause_seconds (HP regen's countdown freezes).
		void note_in_combat(client_session& session, double now);
		// The same for the player behind a health source (live session by pointer or by object id), if any.
		void note_in_combat(const health_source& source, double now);
		// Whether the player is in combat at `now`.
		[[nodiscard]] static bool in_combat(const client_session& session, double now);
		// Normalizes a stat onto 0..1 from the base floor (character_stat_base) to the per-stat cap - the shared
		// ramp behind STR melee / AGI bow damage and pool regen. At/below the floor -> 0, at/above the cap -> 1.
		[[nodiscard]] double stat_ramp(int stat) const;
		// HB-0775: the FULL stats every requirement and the STR / AGI damage read: base + gear + status
		// (game::full_stats), never capped - gear may pass the per-stat cap (user, 2026-10-29).
		[[nodiscard]] hb::shared::game::requirement_stats full_stats_of(const client_session& session) const;
		// The ramp with both ends named, so LEVEL uses it too (1 -> max_level) instead of the stat floor and cap.
		// Pure, for the regen self-test.
		[[nodiscard]] static double ramp_fraction(int value, int floor_value, int cap_value);
		// The world's animation clock: advances every player and creature by step_seconds, as the client does per
		// frame, or a one-shot action never finishes (the 2026-09-09 fault). A whole sweep, since it is cheap.
		void advance_entities(double step_seconds);
		void tick_npcs(double now);
		// --- the attack gate: one reach decision for either victim kind (HB-0395) ---

		// A creature's target as its attack gate asks about it, either kind flattened.
		struct creature_victim
		{
			client_session* player = nullptr; // at most one of these two is set
			npc* creature = nullptr;
			hb::shared::game::tile_coord tile;
			bool ready = false; // alive, on the attacker's map and settled on its tile
		};
		// Resolves the creature's target: a player first, else a live creature, else nothing.
		[[nodiscard]] creature_victim creature_victim_of(const npc& subject, double now);
		// THE ATTACKS (HB-0405, scripts/attack_options.h): what its scripts declare, else one swing out to its
		// template's attack reach.
		[[nodiscard]] scripts::attack_list attacks_of(const npc& subject);
		// A swing always; a spell when script_world::can_cast says so (mana and its cooldown).
		[[nodiscard]] bool attack_usable(const npc& subject, const scripts::attack_option& attack) const;
		// A reach kept to 1..attack_reach_tiles, the framework's one ceiling (HB-0413): sight only governs
		// acquiring a target, so a declared reach is never cut to it. Pure.
		[[nodiscard]] static scripts::reach_band clamped_reach(scripts::reach_band reach);
		// An attack's band as the framework uses it: a swing's reach clamped as above; a spell's band is a soft limit
		// kept to the spell's own cast range, the rule a player's cast is held to (spell_definition::cast_range_tiles,
		// set to attack_reach_tiles at load).
		[[nodiscard]] scripts::reach_band attack_band(const scripts::attack_option& attack) const;
		// THE CAST-FIRST PICK (HB-0413): among the attacks it can use now whose band holds `gap`, one roll over 0..99
		// walks the spells in order by their chance_percent (each its share of all attacks); a roll past them picks one
		// of the swings holding the gap evenly. No attack when the roll misses the spells and no swing holds the gap;
		// `cast_missed` then says a spell did hold it (the creature closes in), as opposed to nothing in reach.
		struct attack_pick
		{
			const scripts::attack_option* attack = nullptr;
			bool cast_missed = false;
		};
		[[nodiscard]] attack_pick pick_attack(const npc& subject, const scripts::attack_list& attacks, int gap,
		                                      int spell_gap);
		// The tile a spell lands on: `tiles_past` tiles beyond `target` on the line caster -> target (the major axis
		// steps one tile at a time), or `target` itself when they share a tile or tiles_past is 0. Pure.
		[[nodiscard]] static hb::shared::game::tile_coord tile_past(hb::shared::game::tile_coord caster,
		                                                            hb::shared::game::tile_coord target, int tiles_past);
		// Where this attack's spell is aimed at `victim_tile`: the aim_past rule applied, then kept to the map and the
		// spell's cast range (else the victim's own tile).
		[[nodiscard]] hb::shared::game::tile_coord spell_aim_tile(const npc& subject, const spell_definition& spell,
		                                                          const scripts::attack_option& attack,
		                                                          hb::shared::game::tile_coord victim_tile);
		// How near its chase closes: the farthest reach of the attacks it can use now (`swings_only`: of its swings,
		// for a creature whose cast roll just missed with no swing in reach).
		[[nodiscard]] int reach_of(const npc& subject, bool swings_only = false);
		// The gate itself, when the cadence allows: both settled, an attack it can use holds the gap, then
		// creature_before_attack, then the act.
		void run_attack_gate(npc& subject, double now);
		// The attack as creature_before_attack left it: a spell cast at the victim (refused: carried by a swing it is no
		// action, else its first swing holding the gap goes), or a swing within its clamped reach (a critical when it
		// says so, HB-0401). A reach the game had to clamp, or a swing out of reach, is counted.
		void use_attack(npc& subject, const creature_victim& victim, int gap, const scripts::attack_option& attack,
		                const scripts::attack_list& attacks, double now);
		// A creature no player may harm (HB-0401, user 2026-10-07: the neutral guard "should also not be attackable by
		// players"): an aggressive one of the neutral faction that is no keeper. A rule, not a data flag. Pure.
		[[nodiscard]] static bool keeps_the_peace(const creature_template& tmpl);
		// A spell a script chose, at the victim's tile under the faction rule: nullopt when it was cast (the cadence
		// charged and the creature turned to face it), else why not. as_swing: the cast rides a shown swing.
		[[nodiscard]] std::optional<scripts::cast_refusal> cast_chosen_spell(npc& subject,
		                                                                     const scripts::attack_option& attack,
		                                                                     const creature_victim& victim, double now);
		// creature_cast_refused, counted as a refused answer of the hook that chose the spell.
		void refuse_creature_cast(npc& subject, std::int32_t spell_id, scripts::cast_refusal reason,
		                          scripts::hook_id chosen_by, double now);
		// THE CAST COOLDOWN (HB-0404): one per creature and spell, its length the script's. Running while `now` is
		// short of its end. Pure.
		[[nodiscard]] static bool cast_cooling_down(const npc& caster, std::int32_t spell_id, double now);
		// Starts the spell's cooldown, `cooldown_ms` from now; 0 or less leaves none running.
		static void start_cast_cooldown(npc& caster, std::int32_t spell_id, int cooldown_ms, double now);
		// After a chosen cast: one that went out starts its cooldown; one refused as out of range starts it unless one
		// is running, so a chase past the spell's reach is not asked every tick; any other refusal starts nothing.
		static void settle_cast_cooldown(npc& caster, std::int32_t spell_id,
		                                 std::optional<scripts::cast_refusal> refused, int cooldown_ms, double now);
		// What creature_before_engage did at a decision (HB-0395): whether the nearest-first search is skipped (a
		// cancel, or a pick taken), and the tile of a target the script switched to (the switch keeps the leash anchor).
		struct scripted_target
		{
			bool skip_search = false;
			std::optional<hb::shared::game::tile_coord> switched_to;
		};
		[[nodiscard]] scripted_target choose_scripted_target(npc& subject, const client_session* owner, double now);
		// creature_after_engage (HB-0405), after a take_target or switch_target: fired when its target changed from
		// `before` to someone.
		void note_engaged(const npc& subject, std::uint32_t before, scripts::engage_cause cause, double now);
		// creature_before_chase (HB-0405): where the chase stops, from `stop_at_tiles` (its farthest usable reach) as
		// the scripts leave it, clamped to 1..its sight (a clamp is counted); `cancel` set when a script skips the plan.
		[[nodiscard]] int scripted_stop_at(const npc& subject, int range, int stop_at_tiles, bool& cancel, double now);
		// The map's regions, or nullptr for a map that is not loaded.
		[[nodiscard]] const hb::shared::game::region_map* regions_of(std::int64_t map_id) const;
		// Re-evaluate one npc's behaviour state and (re)plan its path. now is the loop time in seconds.
		void decide_npc(npc& subject, const hb::shared::game::map_data& map, double now);
		// Paths a wanderer to a random reachable tile within wander_radius of its anchor, at the creature's own
		// delay, with a stay-put chance rolled first.
		void plan_wander_path(npc& subject, const hb::shared::game::map_data& map);

		// --- a posted creature and its post (HB-0274; user, 2026-10-01) ---

		// A posted creature off its post, its path finished: onto the post when it is free; when another body
		// holds it, to a free tile beside it (none free: as near as it can walk), where it stands and tries the
		// post again every combat.creature_post_retry_seconds - with no path search in between.
		void return_to_post(npc& subject, const hb::shared::game::map_data& map, double now);
		// It stands where it is, off its held post: that counts as back (leash_return_done).
		void settle_beside_post(npc& subject, double now);
		// The free, walkable tile beside the post nearest the creature, or nothing when all eight are taken.
		[[nodiscard]] std::optional<hb::shared::game::tile_coord> free_tile_beside_post(
			const npc& subject, const hb::shared::game::map_data& map);

		// --- what a creature may take as a target (HB-0267; user, 2026-10-01) ---

		// Every filter of an acquisition, asked of each candidate INSIDE the lookup, so the nearest candidate
		// that passes them all is found, not the nearest one that is then refused.
		struct prey_terms
		{
			hb::shared::game::combatant_identity self; // the hunter, as the shared relationship reads it
			hb::shared::game::tile_coord anchor;       // where its leash is measured from at an acquisition
			int leash_tiles = 0;
			leash_measure measure = leash_measure::creature;
			double now = 0.0;
			// The attacker it turned on (its target): prey whatever the relationship says, as long as the other tests
			// pass. 0 = none; only a creature cast's faction rule names one (HB-0401).
			std::uint32_t aggressor_id = 0;
		};
		[[nodiscard]] prey_terms prey_terms_of(const npc& subject, const client_session* present_owner,
		                                       double now) const;
		// What a prey search found: at most one of the two is set.
		struct found_prey
		{
			client_session* player = nullptr;
			npc* creature = nullptr;
		};
		// The summoner of a summon, when they are in this world and on its map; nullptr otherwise.
		[[nodiscard]] client_session* present_owner_of(const npc& subject);
		// Is this id the summon's own summoner or another summon of theirs? Never a target, by any path (HB-0455).
		[[nodiscard]] bool owner_side_of(const npc& subject, std::uint32_t id) const;
		// May it take this player / this creature? Entered, alive and on its map; hostile (or terms.aggressor_id);
		// not concealed from it; not under arrival grace; not its own summoner; and inside the leash test the
		// chase-drop asks.
		[[nodiscard]] bool player_is_prey(const npc& subject, const client_session& candidate,
		                                  const prey_terms& terms) const;
		[[nodiscard]] bool creature_is_prey(const npc& subject, const npc& candidate, const prey_terms& terms) const;

		// The creature AI's three costly calls, each timed into m_report_ai (the bench reads it): the two target
		// searches, the path search and the occupancy test. The tick and decide_npc call only these.
		[[nodiscard]] found_prey timed_nearest_prey(const npc& subject, int radius, const prey_terms& terms);
		[[nodiscard]] std::vector<hb::shared::game::tile_coord> timed_find_path(
			std::int64_t map_id, const hb::shared::game::map_data& map, hb::shared::game::tile_coord from,
			hb::shared::game::tile_coord to);
		[[nodiscard]] bool timed_tile_occupied(std::int64_t map_id, int x, int y, std::uint32_t exclude_id);
		// Is any entered, living player within `radius` tiles of the creature? What keeps it awake.
		[[nodiscard]] bool timed_player_near(const npc& subject, int radius);
		// The nearest player on subject's map within `radius` tiles that passes player_is_prey, or nullptr; a
		// tie goes to the earlier session.
		[[nodiscard]] client_session* nearest_prey_player(const npc& subject, int radius, const prey_terms& terms);
		// The nearest OTHER creature within `radius` tiles that passes creature_is_prey, or nullptr; a tie goes
		// to the earlier one in the map's roster. Drives creature-vs-creature aggro (a guard hunting monsters).
		[[nodiscard]] npc* nearest_prey_creature(const npc& subject, int radius, const prey_terms& terms);
		// The nearest prey of EITHER kind in one search (HB-0432): a player and a creature - a summon included - are
		// candidates on equal footing; a distance tie goes to the lower listing order, neither kind preferred.
		[[nodiscard]] found_prey nearest_prey(const npc& subject, int radius, const prey_terms& terms);
		// The entered session with this object id, or nullptr.
		[[nodiscard]] client_session* find_session(std::uint32_t object_id);
		// The entered session playing this CHARACTER, or nullptr (the character is offline). The bridge from a
		// persisted character id to a runtime object id - a ground item's owner goes through it on every send.
		[[nodiscard]] const client_session* find_session_by_character(std::int64_t character_id) const;
		// HB-0900: the entered session of any character of this ACCOUNT, or nullptr (0 matches nobody).
		[[nodiscard]] const client_session* find_session_by_account(std::int64_t account_id) const;
		// The live creature with this object id (== its ucid), or nullptr.
		[[nodiscard]] npc* find_npc(std::uint32_t object_id);
		[[nodiscard]] const npc* find_npc(std::uint32_t object_id) const;

		// --- combat (melee core) ---

		// A player's attack on a creature or player: target, cooldown and PvP gates, then the physical resolve at the
		// impact (combat_resolve.h), wear on both sides, then apply_health_delta applies, announces and kills. With a
		// ranged weapon equipped it is a bow shot instead: the ranged reach and one arrow spent at the click, the falloff damage
		// landing as the arrow arrives (loose_arrow, resolve_pending_arrows).
		void handle_attack(client_session& session, const hb::shared::net::attack_request& request, double now);

		// --- combat (the physical resolve, HB-0770; combat_resolve.h, plans/combat_stats_contract.md sect. 2.1) ---

		// The player's cached profile, rebuilt first when stale.
		[[nodiscard]] const session_combat_profile& combat_profile_of(client_session& session);
		// HB-0488: the remainder (1.0 none) a player's worn element absorb lets through for a hit carrying these
		// aspects, each element it carries capped at combat.absorb.cap_pct and multiplied in.
		[[nodiscard]] double worn_element_scale(client_session& session,
		                                        const hb::shared::game::aspect_set& carried);
		// Builds the profile from the worn, unbroken gear, the stats, the masteries and the statuses.
		[[nodiscard]] session_combat_profile build_combat_profile(const client_session& session) const;
		// HB-0840: a Poisonous affix's four values as the hit path reads them.
		[[nodiscard]] static worn_poison worn_poison_of(const effect_definition& effect);
		// A player striking with `mastery_id`: its mastery on the cached base, plus the dash or critical bonus.
		[[nodiscard]] attacker_profile player_attacker_profile(client_session& session, std::uint8_t attack_type,
		                                                       int mastery_id, bool bow);
		// A creature striking: its hit_ratio plus the dash or melee critical bonus (the latter only when
		// `adds_critical_bonus`); no critical damage (user, 2026-10-28).
		[[nodiscard]] attacker_profile creature_attacker_profile(const npc& subject, std::uint8_t attack_type,
		                                                         bool adds_critical_bonus) const;
		// A creature struck: its dodge, its flat defense, status absorb (its block is asked late, resolve_blow).
		[[nodiscard]] defender_profile creature_defender_profile(const npc& subject) const;
		// The creature a blow may be blocked by through its script hook, asked only at the block roll.
		struct creature_block_ask
		{
			const npc* creature = nullptr; // nullptr: the defender profile's own block chance
			std::uint32_t attacker_id = 0;
			damage_delivery delivery = damage_delivery::melee;
			double now = 0.0;
		};
		// The struck side of a dodged or blocked blow: a player records the striker as the aggressor (an attack is an
		// attack, harm or not), a block wears the player's shield and trains it; a creature wakes. No health delta.
		void note_blow_unharmed(client_session* target_player, npc* target_npc, const health_source& source,
		                        blow_result result, double now);
		// A struck creature, alive, may turn on `source` (combat_design sect. 10), creature_before_retaliate deciding
		// last: called by the health funnel for a blow that hurt and by note_blow_unharmed for one that missed.
		void consider_retaliation(npc& victim, const health_source& source, double now);
		// A player no blow reaches (god mode, arrival grace, invulnerable): decided before the hit roll.
		[[nodiscard]] static bool player_shields_blow(const client_session& target, double now);
		// The same for a blow from `attacker` (a player, or nullptr for a creature): HB-0857's untouchable ability also
		// refuses another player's blow (special_items_contracts.md E.6).
		[[nodiscard]] static bool player_shields_blow(const client_session& target, const client_session* attacker,
		                                              double now);
		// What hook_creature_before_block leaves (0 without a listener), clamped to the hard cap.
		[[nodiscard]] int creature_block_chance(const npc& subject, std::uint32_t attacker_id, damage_delivery delivery,
		                                        double now);
		// A blow from behind: the striker faces the way its target faces.
		[[nodiscard]] static bool blow_from_behind(const hb::shared::game::entity& attacker,
		                                           const hb::shared::game::entity& target);
		// The resolve on the world's rng; a creature target's block chance comes from creature_block_chance.
		[[nodiscard]] physical_outcome resolve_blow(const attacker_profile& attacker, const defender_profile& defender,
		                                            const physical_blow& blow, const creature_block_ask& ask);
		// The owner's combat_stats as the profile stands (the hit ratio of a basic blow with the worn weapon).
		[[nodiscard]] hb::shared::net::combat_stats combat_stats_of(client_session& session);
		// Sends combat_stats when it differs from what the owner last received; world entry forces it.
		void send_combat_stats(client_session& session, bool force);
		// One combat_stats per owner whose profile went stale this pass.
		void flush_combat_stats();
		// Marks the profile stale and the owner's combat_stats owed (bundled by flush_combat_stats).
		static void invalidate_combat_profile(client_session& session);
		// The same by object id (a status change; a creature id is ignored).
		void mark_combat_profile_stale(std::uint32_t object_id);
		// A blocked blow wears the blocker's shield and nothing else.
		void apply_shield_wear(client_session& session);
		// A blow a player's shield blocked: its mastery gains a success.
		void note_blow_blocked(client_session& victim);

		// --- combat (bow shots, HB-0375; plans/completed/bows_and_arrows.md sect. 2-3) ---

		// The equipped, unbroken ranged weapon (shared/game/ranged_attack.h is_ranged_weapon), or nullptr: melee.
		[[nodiscard]] const item_definition* equipped_ranged_weapon(const client_session& session) const;
		// The bag stack of ammunition a weapon firing `weapon_ammo_sub_type` uses, or nullptr: the shot has no ammo.
		// Several matching stacks: the LOWEST row id (the oldest stack) is spent first, deterministically (HB-0464).
		[[nodiscard]] hb::shared::net::inventory_item* find_ammo_stack(client_session& session,
		                                                              int weapon_ammo_sub_type);
		// HB-0463: may this player obtain or wear the item? false for an item locked to another faction.
		[[nodiscard]] static bool item_serves_faction(const client_session& session, const item_definition& def);
		// HB-0502 binding. May this instance leave the character (drop)? False for soulbound_on_pickup, account_bound, or an instance
		// already bound (is_soulbound) - for everyone, GM mode included (HB-0511).
		[[nodiscard]] static bool item_may_leave(const item_definition& def, const hb::shared::net::inventory_item& instance);
		// --- uniqueness groups (HB-0843; world_runtime_unique_groups.cpp). GM mode obeys them (user, 2026-11-09). ---
		// The groups a held row reaches: its type's and slots', its admitted affix's and that affix's slots'; each once.
		[[nodiscard]] std::vector<int> row_unique_groups(const client_session& session,
		                                                 const hb::shared::net::inventory_item& row) const;
		// The groups a copy of `def` with `affix_id` (0 = plain) reaches.
		[[nodiscard]] std::vector<int> copy_unique_groups(const item_definition& def, int affix_id) const;
		// The copies on the person reaching `group_id`: the bag, the worn items and a whole item still arriving.
		[[nodiscard]] int owned_copies(const client_session& session, int group_id) const;
		// The groups of each whole item still arriving in this bag from the warehouse, one entry a copy.
		[[nodiscard]] std::vector<std::vector<int>> arriving_unique_groups(const client_session& session) const;
		// The first owned group (lowest id) that ALL of `incoming` together would pass (several items of one grant may
		// share a group); nullopt when they fit. Each entry: a definition, its affix (0 = plain) and its copies.
		struct unique_incoming
		{
			const item_definition* def = nullptr;
			int affix_id = 0;
			int copies = 0;
		};
		[[nodiscard]] std::optional<int> owned_limit_breach_of(const client_session& session,
		                                                       const std::vector<unique_incoming>& incoming) const;
		// How many more copies of `def` / `affix_id` the owned groups allow (the bag, the worn items and a whole item
		// still arriving from the warehouse count); unique_room_unlimited when no owned group limits it.
		[[nodiscard]] int owned_unique_room(const client_session& session, const item_definition& def, int affix_id) const;
		// The first owned group (lowest id) that `incoming` more copies would pass; nullopt when they fit.
		[[nodiscard]] std::optional<int> owned_limit_breach(const client_session& session, const item_definition& def,
		                                                    int affix_id, int incoming) const;
		// The first equipped group that wearing `equipping` (its type `def`) at `target` would pass. The row itself and
		// every worn piece the equip takes off (worn_pieces_clash) do not count, so a same-slot swap always passes.
		[[nodiscard]] std::optional<int> equip_limit_breach(const client_session& session, const item_definition& def,
		                                                    const hb::shared::net::inventory_item& equipping,
		                                                    hb::shared::game::equip_position target) const;
		// Notice 29 (equip) or 30 (obtain) naming the item refused and the group.
		void send_unique_refusal(client_session& session, hb::shared::net::notice_code code, int item_id, int group_id);
		// Owned check + notice 30 in one: true when refused (one copy of `def` / `affix_id` incoming).
		bool refuse_owned_limit(client_session& session, const item_definition& def, int affix_id, int incoming = 1);
		// Entry and reload: worn copies past an equipped group's limit, or past an owned group's, go into the bag (a
		// worn row already holds a bag slot, so it always fits), the first in equip_position order kept. The row writes
		// go into `unit`; the moves are told at the next settle (notice 91 for an equipped group). Returns how many.
		int shed_unique_worn(client_session& session, write_unit& unit);
		// At the inbox load and a reload: bag copies past an owned group's limit (the worn ones kept first, then the
		// oldest row) go home as one system letter each, naming the item and the group (loc_reference); notice 92.
		// A copy that may not travel or is held for a verdict stays, logged. Returns the letters written.
		std::size_t mail_unique_extras(client_session& session);
		// The slot a worn piece occupies: its recorded slot, else its definition's (a row from before worn_slot).
		[[nodiscard]] static int worn_slot_order(const hb::shared::net::inventory_item& item, const item_definition& def);
		static constexpr int unique_room_unlimited = std::numeric_limits<int>::max();
		// the letter's localized texts (loc_reference keys the client resolves)
		static constexpr std::string_view unique_letter_subject_key = "mail.unique_moved.subject";
		static constexpr std::string_view unique_letter_body_key = "mail.unique_moved.body";
		// The bonus of a complete item set the player wears (HB-0465), none when no set is complete.
		[[nodiscard]] worn_set_bonuses worn_set_bonus(const client_session& session) const;
		// Spends one unit of a bag stack: the quantity drops, or the last unit's row goes; queued, then the snapshot.
		// `stack` is invalid afterwards.
		void consume_ammo_unit(client_session& session, hb::shared::net::inventory_item& stack);
		// A shot's damage before the attacker's output scale and the target's defense: the bow's roll times the
		// falloff, ROUNDED TO NEAREST (half away from zero), plus the arrow's roll, never reduced. Pure.
		[[nodiscard]] static int ranged_raw_damage(int bow_roll, int arrow_roll, double falloff);
		// A shot's raw damage at the click: bow roll x falloff + arrow roll, scaled by the full AGI (HB-0775), then
		// Berserk on {arrow, physical}. A critical's bonus is the resolve's, at the impact.
		// HB-0840: damage_bonus (the worn weapon_damage_bonus) widens the bow's own roll at both ends; dice_sides
		// (G.6) raises its max by dice_sides x the bow's damage_dice. HB-0860: flat_bonus (a day / night weapon's) is
		// added before the output scale.
		[[nodiscard]] int roll_shot_damage(const item_definition& bow, const item_definition* arrow, int dx, int dy,
		                                   int full_agility, double output_scale, int damage_bonus = 0,
		                                   int dice_sides = 0, int flat_bonus = 0);
		// Fires one arrow: rolls it, spends one unit of `ammo` (invalid afterwards), wears the bow and schedules the
		// impact arrow_impact_delay_ms from now.
		void loose_arrow(client_session& session, const item_definition& bow, hb::shared::net::inventory_item* ammo,
		                 std::uint32_t target_id, int dx, int dy, std::uint8_t attack_type, double output_scale,
		                 double now);
		// Lands every arrow whose time has come; called on the resolver poll, as casts are.
		void resolve_pending_arrows(double now);
		// HB-0637: lands every pending swing whose impact has come, earliest first; one cancelled by an earlier landing
		// in the same pass is skipped. Called on the resolver poll, as arrows are.
		void resolve_pending_swings(double now);
		// Resolves the attacker's pending swing now, if one waits: a new swing never drops the last one.
		void flush_pending_swing(std::uint32_t attacker_id, double now);
		// Cancels the attacker's pending swing, if one waits: nothing lands, wears, trains or fires, and observers get
		// a cancelled resolution. The flinch, death, step and warp paths call it.
		void cancel_pending_swing(std::uint32_t attacker_id);
		// One pending swing at its impact, by the attacker's kind; an attacker gone resolves to nothing.
		void land_pending_swing(std::uint32_t attacker_id, const pending_swing& swing, double now);
		// A player's swing at impact: attacker, weapon, target, reach, zone and permission asked again, then the blow
		// (or the bolt), wear and mastery. Anything failed is a miss that trains nothing.
		void land_player_swing(client_session& session, const pending_swing& swing, double now);
		// HB-0840 E.8, G.5: a landed melee blow by a Poisonous weapon rolls its proc chance and poisons the
		// target (one of the two is set) for the effect's lifetime_seconds (NULL = no expiry), each
		// combat.weapon_poison_tick_ms tick rolling [value_min, value_max]. An already-poisoned target takes none;
		// the target's resistance may resist it and sets the shake chance. `poison` is the swinging weapon's, read
		// before its wear (a break never takes the blow's poison away).
		// G.5 (1999): a target's poison resistance, 0..100: a player's Poison Resistance mastery (no item grants any
		// yet), a creature's 0. The landing resist roll and the per-tick shake chance both read it.
		[[nodiscard]] int poison_resistance_of(const client_session* player) const;
		// G.5: the chance a poisoned carrier shakes it off after a tick: max(10, resistance - 10) percent.
		[[nodiscard]] static int poison_shake_pct(int resistance);
		static constexpr int poison_shake_floor_pct = 10;
		static constexpr int poison_shake_offset_pct = 10;
		void apply_weapon_poison(const client_session& session, const std::optional<worn_poison>& poison,
		                         client_session* target_player, npc* target_npc, double now);
		// A creature's swing at impact: the attacker and the target alive, on its map and in reach, then the blow.
		void land_creature_swing(npc& subject, const pending_swing& swing, double now);
		// The seconds from a player's swing request to its impact: the wind-up (game::wind_up_timing at `slow_pct`),
		// stretched by a slowing status, never past the swing floor.
		[[nodiscard]] double player_impact_delay_seconds(double speed_scale, double swing_floor_seconds,
		                                                 int slow_pct, int haste_pct = no_swing_haste_pct) const;
		// HB-0775: one swing's length in seconds, S x (1 + k) (game::wind_up_timing), before any slowing status.
		// HB-0840: S is first shortened by Agile's haste_pct (game::hasted_swing_ms, never below the floor).
		[[nodiscard]] double player_swing_seconds(int slow_pct, int haste_pct = no_swing_haste_pct) const;
		// The least time between two swings: the swing less attack_swing_grace_seconds, stretched by a slowing status.
		[[nodiscard]] double player_swing_floor_seconds(double speed_scale, int slow_pct,
		                                                int haste_pct = no_swing_haste_pct) const;
		// HB-0840: the worn Agile haste the attacker swings or shoots with; none on a resource strike.
		[[nodiscard]] int swing_haste_pct_of(client_session& session);
		// HB-0840: a full swing in ms after Agile's haste (the length an arrow's flight is timed from).
		[[nodiscard]] int hasted_swing_ms(int haste_pct) const;
		static constexpr int no_swing_haste_pct = 0; // no Agile affix
		// HB-0775: how much slower the worn melee weapon swings at the full STR (game::swing_slow_pct); none
		// bare-handed or with a bow.
		[[nodiscard]] int swing_slow_pct_of(const client_session& session) const;
		static constexpr int no_swing_slow_pct = 0; // a full swing
		// The seconds from a creature's swing to its impact: attack_impact_fraction of the attack action the client
		// animates, stretched by a slowing status, never past the creature's next swing.
		[[nodiscard]] double creature_impact_delay_seconds(const npc& subject, double now) const;
		// The row id of the melee weapon the player swings (equipped, unbroken, a melee weapon slot); 0 = bare hand.
		[[nodiscard]] std::uint64_t swung_weapon_row_id(const client_session& session) const;
		// Queues one resolution to the attacker, the target and everyone streaming either, into each connection's
		// swing_resolutions bundle.
		void broadcast_swing_resolution(const hb::shared::net::swing_resolution& resolution);
		// A resolution with no harm (missed or cancelled) for that swing.
		void broadcast_swing_without_harm(std::uint32_t attacker_id, const pending_swing& swing,
		                                  hb::shared::net::swing_outcome outcome);
		// The funnels' announcement of a swing: a pending one resolves (landed or evaded), any other is an attack_event
		// carrying its number, as before HB-0637.
		void announce_swing(const hb::shared::net::attack_event& swing, bool evaded, int damage, bool killed);
		// HB-0637 (user, 2026-10-18: "when taking DoT we should not flinch"): a status tick or a field tick never
		// flinches its victim, so it never cancels a swing or a cast.
		[[nodiscard]] static bool delivery_flinches(damage_delivery delivery);
		// The bolt of a swing at its impact: every swing-time check asked again, then paid and scheduled. True if fired.
		bool fire_pending_bolt(client_session& session, const pending_swing& swing, double now);
		// One arrow lands: on its target wherever it now stands, if it is alive on the shot's map, the shooter is
		// still here and no no-damage zone covers either of them; else wasted.
		void land_arrow(const pending_arrow& arrow, double now);
		// The zone gate of a blow: both maps allow damage and neither the attacker's tile nor the target's is a
		// no-damage pad. Shared by the click and an arrow's impact.
		[[nodiscard]] bool damage_allowed_between(const client_session& attacker, std::int64_t target_map_id,
		                                          int target_x, int target_y) const;
		// A melee swing's raw damage: the worn melee weapon's roll (else the hand's) scaled by STR, the dash
		// bonus, then Berserk. The critical bonus and every cut are the resolve's.
		// HB-0840: a worn weapon_damage_bonus adds to the weapon's min and max (game::affixed_damage_range).
		[[nodiscard]] int roll_swing_damage(client_session& session, std::uint8_t attack_type, double output_scale);
		// The source of a blow struck by a player / by a creature. Named makers rather than raw aggregate
		// init so no call site can fill the session pointer and leave the id disagreeing with it.
		[[nodiscard]] static health_source struck_by(client_session& attacker);
		[[nodiscard]] static health_source struck_by(const npc& attacker);
		// THE one path a player's health changes by (spells.md sect. 5): clamp, aggression, stagger, bar, death,
		// and on harm the armed cast and any conversation end. Signed; `swing` is stamped with the applied number,
		// and every other caller shows the outcome's damage. `delivery` defaults to other for a blowless change.
		health_outcome apply_health_delta(client_session& victim, int delta, const health_source& source,
		                                  const hb::shared::net::attack_event* swing, double now,
		                                  damage_delivery delivery = damage_delivery::other);
		// The same one path for a creature victim, an overload because every difference (no armour, no
		// conversation, experience instead of murder) follows from the victim's kind, never the caller.
		health_outcome apply_health_delta(npc& victim, int delta, const health_source& source,
		                                  const hb::shared::net::attack_event* swing, double now,
		                                  damage_delivery delivery = damage_delivery::other);
		// HB-0638: an invulnerable creature (a keeper, a guide) is no target for harm of any kind. Asked where a
		// target is chosen (spell and field victims, prey) and again in the health and status funnels.
		[[nodiscard]] static bool refuses_harm(const npc& victim) { return victim.entity.is_invulnerable(); }
		// HB-0846: Mana Converting - a surviving melee, arrow or spell blow returns the capped worn percent of its HP
		// loss as MP (a spell hit at least mana_converting_spell_bonus); never a field or a status tick.
		static constexpr int mana_converting_spell_bonus = 1;
		void convert_damage_to_mana(client_session& victim, int damage, damage_delivery delivery);
		// The one entry point for an MP or SP change: clamp, stream the bars, return what was applied. hp is
		// refused (0, logged): it keeps apply_health_delta's funnel, so restore_pool on hp routes there.
		int apply_pool_delta(client_session& subject, hb::shared::game::stat_pool pool, int delta);
		// The creature overload. A creature HAS mp (npc.h) and has NO sp at all, so an sp change on one applies
		// nothing and says so rather than inventing a pool the entity does not have.
		int apply_pool_delta(npc& subject, hb::shared::game::stat_pool pool, int delta);
		// The opening of every creature swing: charge the (status-stretched) ATime cadence and face the victim.
		// Takes the shared entity, so both strikes share one attack rate.
		void begin_creature_swing(npc& subject, const hb::shared::game::entity& victim, double now);
		// The cadence alone (HB-0413): the next attack is a status-stretched ATime away. A swing charges it through
		// begin_creature_swing; a cast roll that missed with nothing to swing charges it here and then walks.
		void charge_attack_cadence(npc& subject, double now);
		// The rest before a creature's next strike: attack_delay_ms less the variance rolled (0 to
		// creatures.attack_variance_ms), floored at min_rest_seconds, then stretched by a slowing status. 1999's
		// NpcProcess timing.
		[[nodiscard]] static double creature_swing_rest_seconds(int attack_delay_ms, int variance_ms,
		                                                        double min_rest_seconds, int tick_ms,
		                                                        double speed_scale);
		// HB-0394, 1999 cadence. One action's beat: delay_ms less cut_ms, floored at floor_seconds, then rounded up
		// strictly past a whole tick_ms (1999's NpcProcess ran on a 300 ms timer and fired on `>`); tick_ms 0 = no
		// rounding.
		[[nodiscard]] static double action_beat_seconds(int delay_ms, int cut_ms, double floor_seconds, int tick_ms);
		// The tick a creature's beats round to: creatures.action_tick_ms, or 0 for a hand-paced creature
		// (move_delay_ms 0), which keeps the cadence it was given.
		[[nodiscard]] int action_tick_ms_of(const npc& subject) const;
		// A creature's own once-rolled addition to its action times: 0..creatures.action_jitter_ms-1.
		[[nodiscard]] int roll_action_jitter();
		// The beat of its next step: ATime plus its jitter; a chase cuts it as a swing is cut (1999 spent the
		// attack behaviour's ATime on every action of a chase).
		[[nodiscard]] double step_beat_seconds(const npc& subject);
		// Sets the next step's glide and rest from a fresh beat: the glide is the walk, or the beat when the walk
		// is longer, and the rest is the remainder. A hand-paced creature keeps its step_interval / step_pause.
		void pace_step(npc& subject);
		// The rest when it does not step (rooted, blocked, staying): its on-tile rest, never under one tick.
		[[nodiscard]] static double on_tile_rest_seconds(const npc& subject);
		// The three global creature factors (worldserver.json creatures.*_factor; 1.0 = as authored).
		[[nodiscard]] static int scaled_creature_damage(int rolled, double damage_factor);
		[[nodiscard]] static int scaled_creature_health(int rolled, double health_factor);
		[[nodiscard]] static double respawn_delay_seconds(int delay_ms, double respawn_rate_factor);
		// CREATURE REGENERATION (creatures.regen_enabled; decisions/server-tuning.md). User-ruled 2026-10-03; each
		// rule is ONE function.
		// No regen in combat: taking damage OR holding a target restarts the wait (regen_time).
		[[nodiscard]] static bool regen_clock_restarts(bool harmed, bool holds_target);
		// regen_percent is a FRACTION of max HP per tick (0.01 = 1%), so it can be fine tuned.
		[[nodiscard]] static double regen_share_of_max_hp(double regen_percent);
		// The HP one tick restores: the share of max HP, floored, at least 1.
		[[nodiscard]] static int regen_tick_amount(int max_hp, double regen_percent);
		// Whether its template authors any regeneration at all.
		[[nodiscard]] static bool regen_authored(const npc& subject);
		// Starts the wait over; a run in hand ends, logged.
		void restart_regen_clock(npc& subject, double now);
		// One awake creature's regeneration for this tick: at most one regen tick, logged at start and finish only.
		void step_creature_regen(npc& subject, double now);
		// CREATURE MANA (HB-0395, plan creature_scripting 6; user 2026-10-07): each creature rolls its own interval
		// at spawn and keeps it; each due regen restores a rolled percent of max MP, capped.
		void start_mana_regen_clock(npc& subject, double now);
		// One awake step: a gap longer than mana_regen_asleep_gap_seconds was asleep, so the timer resumes and
		// nothing is caught up.
		void step_creature_mana_regen(npc& subject, double now);
		// The MP one regen restores: `percent` of max, floored, at least 1 unless the percent is 0. Pure.
		[[nodiscard]] static int mana_regen_amount(int max_mp, int percent);
		// A creature's damage roll for one swing, with creatures.damage_factor applied.
		[[nodiscard]] int roll_creature_damage(const npc& subject);
		// THE one blow a creature deals, whoever takes it (HB-0395): its roll scaled on {melee, physical}, raw. A
		// creature critical adds no damage (HB-0770); the resolve cuts it.
		[[nodiscard]] int creature_outgoing_damage(const npc& subject);
		// The motion of a creature's swing at `target_id`, before the funnel stamps its number.
		[[nodiscard]] static hb::shared::net::attack_event creature_swing_event(const npc& subject,
		                                                                        std::uint32_t target_id,
		                                                                        std::uint8_t attack_type);
		// The HP the Revive button stands a player up with: a share of the maximum, at least 1.
		[[nodiscard]] static int revive_hp_of(int max_hp, double fraction);
		// A creature's blow LANDS on its player target (HB-0637: the impact of creature_strike's swing): the physical
		// resolve, wear, then apply_health_delta, announced as a swing resolution. The attack type is basic, or
		// critical when a script asked for one (HB-0401). A target still loading the map is missed.
		void creature_attack(npc& subject, client_session& target, double now,
		                     std::uint8_t attack_type = attack_type_basic, bool adds_critical_bonus = true);
		// A creature's blow lands on another creature (a guard on a monster): the physical resolve, then
		// apply_health_delta, which also lets the victim retaliate.
		void creature_attack_creature(npc& subject, npc& victim, double now,
		                              std::uint8_t attack_type = attack_type_basic, bool adds_critical_bonus = true);
		// A creature's dodged or blocked swing, as its swing resolution (HB-0770).
		void broadcast_creature_blow_unharmed(const npc& subject, std::uint32_t target_id, std::uint8_t attack_type,
		                                      blow_result result);
		// A creature swings at whichever kind its gate resolved: cadence, facing and the pending attack_event now, the
		// blow at its impact (HB-0637). `reach_tiles` is the swing's reach, judged again at the impact.
		void creature_strike(npc& subject, const creature_victim& victim, double now, int reach_tiles,
		                     std::uint8_t attack_type = attack_type_basic, bool adds_critical_bonus = true);
		// Sends an attack_event to everyone who knows the attacker or the target, plus those two: a union of
		// streamed sets, not geometry, which could name an entity the observer never saw.
		void broadcast_attack(const hb::shared::net::attack_event& event);
		// The same audience for an arrow's landing.
		void broadcast_ranged_impact(const hb::shared::net::ranged_impact& impact);
		// The one audience rule behind both: the attacker, the target, and everyone streamed either.
		void broadcast_to_combatants(const hb::shared::net::message& packed, std::uint32_t attacker_id,
		                             std::uint32_t target_id);
		// That audience rule for one observer: a participant, or streaming either side.
		[[nodiscard]] static bool observes_combat(const client_session& observer, std::uint32_t attacker_id,
		                                          std::uint32_t target_id);
		// Marks a creature dead at `now` for reap_dead_creatures (the event's killed flag drives the animation),
		// shedding the statuses that do not persist through death and announcing the set if it changed.
		void kill_creature(npc& subject, double now, std::uint32_t killer_id = 0);
		// The body of a death with no cause attached: off the live rosters and counts, the AI stopped, the dying pose,
		// non-persistent statuses shed. kill_creature = creature_before_death + this; dismiss_summon = this alone.
		void lay_creature_dead(npc& subject, double now);
		// creature_before_death (HB-0395), before it is marked dead: a death spell a script names casts on its own tile.
		void cast_death_spell(npc& subject, std::uint32_t killer_id, double now);
		// A kill's credit (HB-0395): creature_on_death on the creature's table (the experience as it leaves it, 0
		// grants nothing), then player_after_kill for the killer.
		void credit_creature_kill(client_session& killer, const npc& victim, std::uint64_t award, double now);
		// HB-0875: a kill's drops (plans/creature_drops.md 4). None for a drops_nothing template, a summon or a kill
		// with no player killer. Each pass rolls the primary list, the secondary list and the gold, each success on the
		// next free tile of one clockwise spiral round the corpse; open loot (no owner). Returns the drops placed.
		// Plan 4.5a: each pass's primary and gold land at once; every pass's secondary is rolled at death and lands
		// together after one delay in combat.drops.secondary_delay_*_ms, the corpse held until then. Returns the drops
		// placed at death.
		std::size_t roll_creature_drops(const npc& creature, const client_session* killer, double now);
		// One kill's spiral walk, carried from the death to its secondary landing.
		struct drop_walk
		{
			std::int64_t map_id = 0;
			int corpse_x = 0;
			int corpse_y = 0;
			int cursor = 0;         // the next spiral index to try
			std::size_t placed = 0; // this leg's drops placed and lost
			std::size_t lost = 0;
			std::int64_t creature_id = 0; // HB-0885: the dropper (hb_world creatures.id), each whole drop's provenance
		};
		// One rolled copy or stack, waiting to land; the item is re-resolved by id when it lands.
		struct drop_copy
		{
			int item_id = 0;
			int quantity = 1;
			std::optional<hb::shared::game::item_affix_roll> affix;
		};
		// A kill's secondary rolls, landing at land_at (monotonic seconds). Not persisted: a shutdown loses them.
		struct pending_secondary_drop
		{
			std::uint32_t corpse_id = 0; // held back from the reaping until this lands
			double land_at = 0.0;
			std::string creature_name;
			drop_walk walk;
			std::vector<drop_copy> copies;
		};
		// A copy onto the walk's next free spiral tile (blocked and full tiles passed over); false = lost.
		bool place_creature_drop(drop_walk& walk, const drop_copy& copy, write_unit& unit);
		// A list's one roll as the copies it lands: stacks of max_stack, or one unit each with its own affix roll.
		[[nodiscard]] std::vector<drop_copy> roll_drop_list_copies(const drop_list* list, std::string_view creature_name);
		// Lands every pending secondary whose delay has run out; the world tick calls it before the reaping.
		void land_secondary_drops(double now);
		// Whether a corpse still waits for its secondary landing (the reaping keeps it until then).
		[[nodiscard]] bool corpse_awaits_drops(std::uint32_t corpse_id) const;
		// The spiral's tile `index` as an offset from the corpse: 0 = the corpse, then ring 1 clockwise from east,
		// ring r from (r, 1 - r) (1999 ITEMSPREAD_FIEXD_COORD, generalized past its 25 tiles).
		[[nodiscard]] static hb::shared::game::tile_coord drop_spiral_offset(int index);
		// How many tiles a spiral of `ring_limit` rings holds, the corpse's included.
		[[nodiscard]] static int drop_spiral_tile_count(int ring_limit);
		// The first spiral index at or past `cursor` whose tile `usable` accepts (an offset is passed); nullopt when
		// none is left inside the ring limit.
		[[nodiscard]] static std::optional<int> find_drop_tile(
			int cursor, int ring_limit, const std::function<bool(hb::shared::game::tile_coord)>& usable);
		// One pass's gold: the template's chance times `chance_multiplier`, then an amount uniform in its range; 0 = none.
		[[nodiscard]] static int roll_gold_amount(const creature_template& tmpl, double chance_multiplier,
		                                          const drop_draw& draw);
		// The damage hooks inside the health funnel (HB-0395), after armour, before HP lands: the attacker's
		// (player_on_attack or creature_on_attack) then the victim's on_hit. Returns the damage to land, never below 0.
		[[nodiscard]] int scripted_damage(client_session& victim, const health_source& source, int damage,
		                                  damage_delivery delivery, bool critical, double now);
		[[nodiscard]] int scripted_damage(const npc& victim, const health_source& source, int damage,
		                                  damage_delivery delivery, bool critical, double now);
		// The attacker's on_attack, whichever kind it is (Q4, HB-0405: a creature's every delivery, as a player's).
		// Self-harm is no attack.
		[[nodiscard]] int attacker_damage_buff(const health_source& source, scripts::victim_kind victim,
		                                       std::uint32_t victim_id, int damage, damage_delivery delivery,
		                                       bool critical, double now);
		// creature_after_attack for a creature's harm that reached the funnel past every hook (HB-0405).
		void note_creature_attack_landed(const health_source& source, scripts::victim_kind victim,
		                                 std::uint32_t victim_id, damage_delivery delivery, int damage, bool killed,
		                                 double now);
		// A kill's experience: the instance's rolled difficulty mapped into the template's experience band, then
		// gained_factor. Always >= 1.
		[[nodiscard]] std::uint64_t creature_experience_award(const npc& subject,
		                                                      const creature_template& tmpl) const;
		// Re-derive the three max pools from the session's current stats (their formulas carry a level + stat
		// term). Callers that change stats or level recompute here, then reconcile current pools themselves.
		void recompute_max_pools(client_session& session);
		// Where experience comes from: the experience hook's input (HB-0395).
		enum class experience_source : std::uint8_t
		{
			creature_kill,
			other, // a test or tool grant
		};
		// Adds experience, crossing every level it covers (a level-up recomputes max pools and full-heals, but only up to
		// experience.level_up_full_heal_last_level), and
		// always pushes entity_experience.
		void grant_experience(client_session& session, std::uint64_t amount, experience_source source);
		// What world entry makes of a stored build (user, 2026-10-03): stats are enforced, never refused.
		struct stat_check
		{
			std::string reasons; // empty = a sound build; else why all seven went back to the base
			int earned = 0;      // creation points + points_per_level x (level - 1)
			int allocated = 0;   // the seven stats less 7 x the base, after any reset
			int unspent = 0;     // earned - allocated, never below 0
		};
		// A stat over `stat_cap_per` or under the base, or more spent than earned, sets all seven to the base and
		// makes every earned point unspent; a sound build is left alone. `stats.level` is read, never changed.
		[[nodiscard]] static stat_check check_entry_stats(stat_block& stats, int stat_cap_per, int points_per_level);
		// The points a character at `level` has earned: the creation points + points_per_level x (level - 1).
		[[nodiscard]] static int earned_stat_points(int level, int points_per_level);
		// The points the seven stats spend past the base.
		[[nodiscard]] static int allocated_stat_points(const stat_block& stats);
		// The highest level the character may hold: max_level, or traveler_level_cap while a traveler (HB-0515).
		[[nodiscard]] int level_ceiling_of(const client_session& session) const;
		// The seven stat fields in canonical order (primary_stats_of's), for code that sets them.
		[[nodiscard]] static std::array<int*, hb::shared::game::primary_stat_count> primary_stat_fields(
			stat_block& stats);
		// New maxes after a stat or level change; current pools only come down to them, never up.
		void refresh_max_pools_no_heal(client_session& session);
		// --- GM character commands (HB-0732) ---
		// One atomic unit of book rows, the book, then one spell_learned each, in the order given.
		void teach_spells(client_session& session, std::span<const spell_definition* const> spells);
		// Forgets the given book spells in one unit: rows, book, an armed cast that lost its spell, one spell_forgotten.
		void forget_spells(client_session& session, std::span<const int> spell_ids);
		// grant_experience's state half: true when a level was gained. Pushes no experience
		// or stats message, but a level that pays gold queues its unit and sends the inventory snapshot (pay_level_gold).
		// `banked` (when given) receives what entered the experience bank: `amount` less what a cap dropped (HB-0789).
		// A traveler at its cap gets the traveler_level_cap notice here (HB-0790), throttled per character.
		[[nodiscard]] bool advance_experience(client_session& session, std::uint64_t amount,
		                                      std::uint64_t* banked = nullptr);
		// HB-0790: sends traveler_level_cap unless one went within experience.traveler_cap_notice_seconds.
		void notify_traveler_cap(client_session& session);
		// HB-0782: the gold the levels after `old_level` up to `new_level` pay (experience.level_gold per level through
		// level_gold_last_level).
		[[nodiscard]] std::int64_t level_gold_for(int old_level, int new_level) const;
		// HB-0782: pays `amount` in ONE unit with the character's level, experience and stats rows, so a crash cannot
		// keep the gold and lose the level. Into the purse (notice level_gold_paid), or when it does not fit by a system
		// letter whose insert is INSIDE that unit (notice level_gold_mailed; HB-0788); an error when neither lands.
		// advance_experience calls it, so every level gain pays exactly once.
		void pay_level_gold(client_session& session, std::int64_t amount, bool send_snapshot);
		// Crosses the levels the current curve says the held experience covers (a reloaded curve, a login under a
		// new one); never at the cap, where it would drop the experience held. True when a level was gained.
		[[nodiscard]] bool settle_level(client_session& session);
		// entity_experience: level, experience into it, the next requirement and the three pools. `gained` is the
		// experience this update granted (HB-0789); 0 for login, GM set and curve reload sends.
		void send_experience(client_session& session, std::uint32_t gained = 0);
		// Applies a batch of stat-point spends all-or-nothing against the pool and per-stat cap (negatives
		// refused), persists and answers stats_updated; a refused batch re-sends the unchanged truth.
		void handle_allocate_stats(client_session& session, const hb::shared::net::allocate_stats_request& request);
		// Queue a stats_updated to the client carrying the current authoritative stats, unspent pool, and vital
		// pools. A pure serializer of present state - the caller recomputes vitals first when they changed.
		void send_stats_updated(client_session& session);
		// Kills a player in place (dead, 0 hp, the dying pose; no warp until a revive), cancels any cast and sheds
		// the statuses that do not persist through death, announcing the set a revive stands up with.
		void kill_player(client_session& session, double now);
		// HB-0483: the map a faction calls home (the starting map for a traveler or an unloaded home).
		[[nodiscard]] std::int64_t home_map_for(hb::shared::game::faction affiliation) const;
		// HB-0483: where a character enters. The stored position when it is usable, else the faction home's initial
		// point, else the starting map's; nullopt only when none of them resolves. `recalled` is set for a fallback.
		struct entry_placement
		{
			std::int64_t map_id = 0;
			spawn_point spawn;
			bool recalled = false;
		};
		[[nodiscard]] std::optional<entry_placement> place_entry(const stored_character& loaded,
		                                                         const std::string& character_name) const;
		// HB-0767: where a revive lands, at any level: the enemy city's death sends a citizen to that faction's jail
		// (jail = true, the caller locks them in); otherwise the faction's Hall of Rebirth; a traveler, or an unloaded
		// map, the starting map. Crusade lock-out timers (1999's m_iDeadPenaltyTime) would be decided here.
		struct revive_target
		{
			map_teleport teleport{};
			bool jail = false;
		};
		[[nodiscard]] revive_target revive_target_for(const client_session& session) const;
		// HB-0767: the jail lock. Held in a jail until jail_locked_until; pads and Recall refuse meanwhile.
		[[nodiscard]] bool jail_locked(const client_session& session) const;
		[[nodiscard]] bool is_jail_map(std::int64_t map_id) const;
		void lock_in_jail(client_session& session, double now);
		// Seconds of the sentence left (0 when free); what character_jail.remaining_seconds holds.
		[[nodiscard]] double jail_remaining_seconds(const client_session& session) const;
		// Login: put back a stored sentence with `remaining` seconds left (a relog keeps the time, 1999 rule).
		void restore_jail_lock(client_session& session, double remaining, std::int64_t jail_map);
		// Clears the lock and the stored row, and hides the label (jail_status {0, 0}) if a lock or release was running.
		void release_jail(client_session& session);
		// The sentence ran out: deletes the row, tells the player jail_status {5, releasing}, and schedules the warp home.
		void begin_jail_release(client_session& session);
		// A prisoner found off their jail map is warped back to its spawn point, lock unchanged.
		void return_to_jail(client_session& session);
		// Tells the player alone the seconds left (rounded up), when a lock stands.
		void send_jail_status(client_session& session);
		// Each poll: starts the release of every sentence that has run out, warps home those whose countdown ended,
		// and every jail_return_check_seconds returns prisoners found off their jail map.
		void update_jail_locks();
		// Revive a dead player: clear the dead flag, restore full hp, and warp to revive_target_for (the Hall of Rebirth,
		// home town spawn), snapping + re-streaming there and refreshing the hp bar. Reuses the warp path.
		void revive_player(client_session& session, double now);
		// The dead player chose to revive (revive_request): revive_player, ignored unless actually dead.
		void handle_revive(client_session& session, const hb::shared::net::revive_request& request, double now);
		// Recalls a player to a random spawn of their faction-home town: Recall's teleport outcome (spells.md 4.50
		// item 6), its only caller since the debug binding was retired 2026-09-15. Does not gate on death.
		void recall_player(client_session& session);
#ifdef DEF_CLAUDE_TESTING
		// DEBUG (debug_kill_request): hands the requester's remaining hp to apply_health_delta as one blow with no
		// attacker, so a corpse is reachable by the real death route. Entered sessions only.
		void handle_debug_kill(client_session& session, const hb::shared::net::debug_kill_request& request,
		                       double now);
		// DEBUG (debug_status_request, HB-0409): a status on the requester or on a creature in its view - a visual-only
		// one through set_aura, any other through set_status_effect with the requester as source. Anything else is
		// refused with one debug line.
		void handle_debug_status(client_session& session, const hb::shared::net::debug_status_request& request,
		                         double now);
		// DEBUG (debug_teleport_query, HB-0753): answers the caller with its map's teleport rows as booted and every
		// loaded map. Read-only; entered sessions only (dispatch_entered_message).
		void handle_debug_teleport_query(client_session& session, const hb::shared::net::debug_teleport_query& request);
#endif
		// Retire creatures whose dying linger has elapsed: tell every observer that knows them they vanished and
		// erase them from the live population. (Respawn on the spawn timer is a later slice.)
		void reap_dead_creatures(double now);
		// Whether a summon has lost its summoner: the summoner is in this world and either on another map or past
		// summon_abandon_radius_tiles. nullptr (no summoner online) is never abandoned: logout dismisses a
		// summoner's summons already.
		[[nodiscard]] static bool summon_abandoned(const npc& summon, const client_session* summoner);
		// Whether a live summon is due to be dismissed at `now`, and why; nullopt when it stays.
		[[nodiscard]] std::optional<scripts::despawn_reason> summon_dismissal(const npc& summon, double now,
		                                                                      bool check_abandoned) const;

		// --- spells (.claude/design/plans/partial/spells.md; the wire contract is 4.32) ---

		// The gates a status can impose, collapsed over everything an entity carries. speed_scale is an ACTION-TIME
		// multiplier, derived by inverting the product of speed_modifier_factor (fold_speed_factor).
		struct status_gates
		{
			bool blocks_move = false;
			bool blocks_attack = false;
			bool blocks_cast = false;
			bool blocks_pickup = false;
			// Every member is a permission again since legacy world 0106 dropped cast_success_modifier_pct.

			// Hidden from enemies (Invisibility #32, spells.md 4.50 item 20): an OR, read by the entity streamer.
			bool concealed = false;
			// Movement controls reversed (Illusion Movement #77/#95): composed here and deliberately unread by the
			// server (see status_effect_definition::inverts_movement).
			bool inverts_movement = false;
			double speed_scale = 1.0;
		};
		[[nodiscard]] status_gates gates_of(const std::vector<active_status>& statuses) const;

		// The action gates compose by OR, so any live status imposes its gate - a permission, unlike the speed
		// factor's product, and kept apart on purpose. Pure for self_test_status_gate_composition.
		[[nodiscard]] static status_gates fold_action_gates(status_gates running,
		                                                     const status_effect_definition& status);

		// Does this outcome hurt what it lands on? Damage, drain and an afflicting status do; the category is no
		// term, so safe mode lets a self-cast Cancellation strip your own wards (a user bug report).
		[[nodiscard]] static bool outcome_harms_subject(int kind, bool status_is_affliction);

		// Speed composes as the PRODUCT of every live speed_modifier_factor: fold one status in, starting from
		// speed_modifier_factor_normal. Nothing is clamped here; two 50% cuts give 0.25.
		[[nodiscard]] static double fold_speed_factor(double running, double authored);
		// Floors the composed factor and inverts it into the ACTION-TIME scale, exactly once however many statuses
		// folded in. Both are pure for self_test_speed_composition.
		[[nodiscard]] static double speed_scale_of(double composed_factor);

		// Restores the spell book the preload read; a row whose spell the catalog did not load is kept, warned
		// about and not served, and an unmet requirement never unlearns (spells.md 4.14).
		void load_character_spells(client_session& session, const std::vector<stored_spell>& spells);

		// --- professions (HB-0645; world_runtime_professions.cpp) ---
		// One hb_world professions row as the server holds it; top_step_cost never leaves the server.
		struct profession_definition
		{
			std::uint16_t id = 0;
			std::string internal_name;
			hb::shared::game::profession_kind kind = hb::shared::game::profession_kind::primary;
			int skill_max = hb::shared::game::profession_skill_max; // its own span: Cooking 100, Mining 400
			int top_step_cost = 0;
			std::int64_t learn_cost_gold = 0;
		};
		// archetypes.internal_name of the Traveler start path (HB-0661): matched by name, never by id.
		static constexpr std::string_view traveler_archetype_name = "traveler";
		static constexpr std::uint8_t no_path_chosen = 0; // client_session::archetype_id of a character with no path
		// May this character learn a profession? A GM always; otherwise only with a path chosen that is not Traveler.
		[[nodiscard]] bool path_may_learn_professions(const client_session& session) const;
		// Reads hb_world professions whole; a failed read or a row with no positive top_step_cost refuses the boot,
		// and so does an item or a resource rule naming a profession the roster lacks.
		void load_profession_roster(hb::shared::db::database& world);
		[[nodiscard]] const profession_definition* profession_of(std::int64_t profession_id) const;
		// Restores the preloaded rows; a row whose profession the roster lacks is kept in the table, warned about
		// and not served (as the masteries do).
		void load_character_professions(client_session& session, const std::vector<stored_profession>& professions);
		// The character's professions, complete, to the owner alone (profession_skills).
		void send_profession_skills(client_session& session);
		// The learned entry, or nullptr.
		[[nodiscard]] static hb::shared::net::profession_skill_entry* learned_profession(client_session& session,
		                                                                                std::int64_t profession_id);
		// THE ONE GAIN PATH: adds `hundredths` on the profession curve; marks the session (bundled send and save).
		// False when nothing moved (not learned, 0 units, at the top).
		bool raise_profession(client_session& session, std::int64_t profession_id, std::uint32_t hundredths);
		void flush_profession_sends();
		// Appends one row update per unsaved profession to `unit` and clears the set (the save and the timer).
		void take_profession_progress(client_session& session, write_unit& unit);
		// The timer's flush: a unit per session with unsaved profession progress.
		void flush_profession_progress();
		// profession_learn_request: at the open trainer of that profession, charged learn_cost_gold in the row's unit.
		void handle_profession_learn(client_session& session, const hb::shared::net::profession_learn_request& request);
		// profession_unlearn_request: anywhere; the row and its skill go.
		void handle_profession_unlearn(client_session& session,
		                               const hb::shared::net::profession_unlearn_request& request);

		// --- resource nodes (HB-0645; world_runtime_resources.cpp) ---
		// One hb_world gameobject_spawn_areas row with its members, and its live state.
		struct resource_area
		{
			std::int64_t id = 0;
			std::int64_t map_id = 0;
			int range_x = 0;
			int range_y = 0;
			int range_width = 0;
			int range_height = 0;
			int spawn_limit = 0;
			double respawn_delay_seconds = 0.0;
			// (gameobject_id, weight), weight > 0
			std::vector<std::pair<std::int64_t, int>> members;
			std::vector<std::uint32_t> alive; // placed node instance ids
			// When each depleted node's slot may refill (a slot is held until then).
			std::vector<double> respawn_due;
			// Candidate tiles refused as dead_spots (the node would cut the only route through), since boot.
			int dead_spots_rejected = 0;
		};
		// A live node's remaining strikes and what placed it: a spawn area, (HB-0676) a map's rock spawner, or (HB-0750)
		// the map itself, for a static tree.
		struct resource_node_state
		{
			std::size_t area_index = 0;
			int hits_left = 0; // charges left: a rock's drops, a tree's logs
			std::int64_t rock_map_id = no_map_id; // the rock spawner's map; no_map_id = an area's node (area_index)
			// HB-0750: a static tree's map (no_map_id = not a tree), the landed strikes into its current log, shared by
			// every striker, and that log's draw in [0, wood_log_draw_scale)
			std::int64_t tree_map_id = no_map_id;
			int log_strikes = 0;
			int log_draw = 0;
		};
		// HB-0750: a felled tree waiting to return at its own spot (world clock), never stored.
		struct felled_tree
		{
			std::uint32_t object_id = 0;
			std::int64_t map_id = 0;
			double due_seconds = 0.0;
		};
		// The most tile draws one area makes per tick while filling (a crowded rectangle retries next tick).
		static constexpr int resource_place_attempts_per_tick = 32;
		// The dead_spot search box, tiles each way from the anchor. A footprint spans a few tiles, so any local detour
		// around it fits; a detour that must leave the box counts as cut, which only ever spawns fewer rocks.
		static constexpr int dead_spot_search_radius_tiles = 4;
		// HB-0676: how the detour flood moves. eight_way allows corner cuts (the default: areas, stations, nodes);
		// four_way forbids them, so a rock is refused where the route past it survives only as a diagonal squeeze.
		enum class dead_spot_flood
		{
			eight_way,
			four_way,
		};
		// A DEAD_SPOT: blocking the anchor and its footprint would split the passable tiles around it from each other
		// (within dead_spot_search_radius_tiles; the flood is 8-way by default, 4-way for rocks), cutting the only route
		// in or out. A bounded local flood fill.
		[[nodiscard]] static bool is_dead_spot(const hb::shared::game::map_data& map, int x, int y,
		                                       std::span<const hb::shared::game::footprint_offset> footprint,
		                                       dead_spot_flood flood = dead_spot_flood::eight_way);
		// Reads hb_world gameobject_spawn_areas + members; an area naming no resource type is a fault (left out).
		void load_resource_areas(hb::shared::db::database& world);
		// Fills every area toward spawn_limit; slots of depleted nodes wait for their respawn time.
		void tick_resource_areas(double now);
		// One placement attempt for the area: a weighted member at a free random tile in its rectangle.
		[[nodiscard]] bool place_area_node(std::size_t area_index);
		// An attack_request whose target is a resource node: the strike gates, then a pending swing (HB-0637) that
		// lands at now + impact_delay_seconds. Called by handle_attack past its swing floor.
		void handle_resource_strike(client_session& session, const hb::shared::net::attack_request& request,
		                            double now, double impact_delay_seconds);
		// A pending resource strike at its impact: the gates again, then the harvest roll, the gain, the wear and the
		// depletion, announced as the swing's resolution.
		void land_resource_strike(client_session& session, const pending_swing& swing, double now);
		// HB-0662: after a successful harvest, walks rule.yields rarest first: the first tier whose chance (at the
		// miner's skill) hits drops its table's result on the miner's tile and ends the strike; a miss falls through.
		// A rolled drop, not yet on the ground: the strike broadcasts its resolution first, then places the grants.
		struct resource_drop
		{
			int permille = 0; // the tier's chance that hit (for the console line)
			std::vector<drop_grant> grants;
		};
		// Rolls the tiers and the hit tier's table; null when nothing dropped. A drop that a full tile later loses
		// still counts (a charge is spent).
		std::optional<resource_drop> roll_resource_drop(const gameobject_resource_rule& rule, int skill);
		// Puts a rolled drop on the miner's own tile.
		void place_resource_drop(client_session& session, const resource_drop& drop, std::int64_t gameobject_id);
		// A fresh node's charges: uniform in [floor, rule.hits_to_deplete], the floor clamped to the ceiling.
		int roll_resource_charges(const gameobject_resource_rule& rule,
		                          int floor = hb::shared::game::resource_min_charges);
		// The strike gates on `node_id` for `session`: the node on their map within reach, the tool, the learned
		// profession and its skill. Sends the refusal notice when `notify`. Null when a gate refuses.
		struct resource_strike_gates
		{
			const map_object_instance* node = nullptr;
			const gameobject_resource_rule* rule = nullptr;
			hb::shared::net::inventory_item* tool = nullptr;
			int skill = 0;
		};
		[[nodiscard]] std::optional<resource_strike_gates> pass_resource_strike_gates(client_session& session,
		                                                                              std::uint32_t node_id, bool notify);
		// The equipped, unbroken item that serves `rule` (type, sub-type and profession), or nullptr.
		[[nodiscard]] hb::shared::net::inventory_item* resource_tool_of(client_session& session,
		                                                                const gameobject_resource_rule& rule);
		// The skill gain and the tool wear every landed strike earns (HB-0645), whatever it yielded.
		void train_and_wear(client_session& session, const resource_strike_gates& gates);
		// --- trees (HB-0750; world_runtime_trees.cpp): static placements felled by Wood Gathering ---
		// Gives every standing static resource placement its node state (fresh logs) and drops the state of any whose
		// type lost its rule. Boot, and after a catalog swap.
		void seed_tree_nodes();
		// A standing tree's fresh state: its logs rolled, its first log drawn.
		[[nodiscard]] resource_node_state fresh_tree_state(std::int64_t map_id, const gameobject_resource_rule& rule);
		// A tree strike at its impact (the gates passed): one more strike into the shared log; the strike that completes
		// it drops the log on the striker's tile and spends one of the tree's logs, the last one fells it.
		void land_tree_strike(client_session& session, const pending_swing& swing, const resource_strike_gates& gates,
		                      resource_node_state& node_state, double now);
		// Fells a tree whose last log was cut: streamed as a stump (felled=1), footprint stays blocked, respawn queued. False
		// (nothing changed) when it is not a standing static placement.
		[[nodiscard]] bool fell_tree(std::uint32_t object_id, std::int64_t map_id, double now);
		// Stands every due felled tree back up (object_appeared felled=0); the tile never opened, so nothing holds it.
		void tick_felled_trees(double now);
		// Whether a region rebuild reports its cost past region_rebuild_report_seconds: the boot's one pass per map does
		// not, a rebuild while serving (a fell, a return, a catalog swap) does.
		enum class region_rebuild_report
		{
			quiet,
			past_threshold,
		};
		// Builds a map's path regions from its tiles (boot, and after its blocking moved); the seconds it took.
		double rebuild_regions_of(std::int64_t map_id,
		                          region_rebuild_report report = region_rebuild_report::past_threshold);
		// A region rebuild slower than this is reported on the console (HB-0750: one per felled or returned tree).
		static constexpr double region_rebuild_report_seconds = 0.005;
		// Whether a living body or a corpse stands on the anchor or a footprint tile of `definition` at (x, y).
		[[nodiscard]] bool body_on_footprint(std::int64_t map_id, const gameobject_definition& definition, int x, int y);
		// Removes a depleted node, tells everyone who knew it, and holds its area slot for the respawn delay.
		void deplete_resource_node(std::uint32_t object_id, double now);
		// Re-streams objects to every entered player on the map (a node appeared or went).
		void restream_objects_on(std::int64_t map_id);
		// Why a checked resource placement refused a tile (the caller counts dead_spots).
		enum class resource_place_refusal
		{
			none,
			tile,      // not a resource type, or the tile or its footprint is not free (map_service)
			body,      // a living body or a corpse on the anchor or a footprint tile
			dead_spot, // the node would cut the only route through
		};
		struct resource_placement
		{
			std::optional<std::uint32_t> object_id;
			resource_place_refusal refusal = resource_place_refusal::none;
		};
		// Every placement check a node needs, then the placement; the caller registers it in m_resource_nodes.
		[[nodiscard]] resource_placement place_checked_resource_node(std::int64_t map_id, std::int64_t gameobject_id,
		                                                             int x, int y,
		                                                             dead_spot_flood flood = dead_spot_flood::eight_way);

		// --- the dungeon rock spawner (HB-0676; world_runtime_rocks.cpp) ---
		// One map's spawner settings from hb_world: maps.rock_density / rock_tier and its draw tables.
		struct rock_map_settings
		{
			std::int64_t map_id = 0;
			int density = 0;
			int map_tier = 0;
			rock_tier_tables tables;
		};
		static constexpr std::string_view rock_tile_cooldowns_table = "rock_tile_cooldowns";
		static constexpr std::string_view rock_nodes_table = "rock_nodes";
		static constexpr std::string_view rock_clusters_table = "rock_clusters";
		static constexpr std::string_view rock_respawns_table = "rock_respawns";
		static constexpr std::string_view rock_respawns_key = "id";
		static constexpr std::string_view unit_rock_boot = "rock boot";
		static constexpr std::string_view unit_rock_change = "rock change";
		// Constructor: reads every map with rock_density > 0 and its tier tables; a map whose tables name no resource
		// type is left out (logged). Cheap: the pools are baked in build_rock_spawners.
		void load_rock_settings(hb::shared::db::database& world);
		// run(), before the creatures spawn: bakes each map's pool (cost logged), seeds the respawn ids and restores the
		// hb_gamedata state; a map with no cooling tile and no live rock fills on the first tick.
		void build_rock_spawners(hb::shared::db::database& gamedata);
		// Every spawner's fill, due respawns and cooldown sweep; their writes go as one unit per map.
		void tick_rock_spawners(hb::shared::util::unix_seconds now);
		// The world's half of a rock placement: the checked placement, registered as the spawner's node.
		[[nodiscard]] std::optional<std::uint32_t> place_rock_node(std::int64_t map_id, int x, int y,
		                                                           std::int64_t gameobject_id);
		// place_rock_node bound to one map, as the spawner calls it.
		[[nodiscard]] rock_place_fn rock_placer(std::int64_t map_id);
		// A rock node was mined out (its node already gone): its spawner cools the tile and queues the respawn.
		void rock_mined(std::int64_t map_id, std::uint32_t object_id, hb::shared::util::unix_seconds now);
		// The spawner's journal as one atomic gamedata unit (nothing when it is empty).
		void persist_rock_writes(rock_spawner& spawner, std::string_view label);
		[[nodiscard]] static write_op rock_write_op(std::int64_t map_id, const rock_write& write);
		[[nodiscard]] static const row_shape& rock_node_row_shape();
		[[nodiscard]] static const row_shape& rock_cluster_row_shape();
		[[nodiscard]] static const row_shape& rock_cooldown_row_shape();
		[[nodiscard]] static const row_shape& rock_respawn_row_shape();
		[[nodiscard]] rock_spawner* rock_spawner_of(std::int64_t map_id);

		// --- the herb spawner and gathering (HB-0815; world_runtime_herbs.cpp, the algorithm in herb_spawner.cpp) ---
		// One map's herb settings from hb_world: maps.herb_density, and whether its rock_density makes it underground.
		struct herb_map_settings
		{
			std::int64_t map_id = 0;
			int density = 0;
			bool underground = false;
			int difficulty_tier = 0;       // HB-0834: maps.difficulty_tier, gates which herbs grow (C.8)
			int regrow_players = 0;        // HB-0834: maps.herb_regrow_players, 0 = clock regrowth (C.9)
		};
		// The world migration that adds maps.difficulty_tier / herb_regrow_players and herbs.min_map_tier (after
		// 0182_herbalism's herb tables); named when they cannot be read.
		static constexpr std::string_view required_herb_migration = "0184_alchemy";
		// Whether a map with herb_density > 0 may grow herbs: an unrated map (tier 0) warns once and grows none (B.6).
		[[nodiscard]] static bool herb_map_rated(const herb_map_settings& settings);
		// The sessions entered on a map (alive or dead, invisible, GM): C.9's P.
		[[nodiscard]] int players_on_map(std::int64_t map_id) const;
		// Constructor: reads every map with herb_density > 0. Cheap: the pools are baked in build_herb_spawners.
		void load_herb_settings(hb::shared::db::database& world);
		// run(), before the creatures spawn: bakes each herb map's pools (cost logged); the first tick fills them.
		void build_herb_spawners();
		// The terrain a map's pools are built from: its placements, entries, fixed spawn points and the grass file.
		[[nodiscard]] herb_terrain herb_terrain_of(std::int64_t map_id, bool underground) const;
		// The herbs the spawner may grow: each catalog herb with a variant and an item the world defines.
		[[nodiscard]] std::vector<herb_kind> herb_kinds() const;
		// Every spawner's fill and due respawns; a map that gained plants is restreamed once.
		void tick_herb_spawners(double now);
		// The world's half of a plant placement: the map's herb placement, with no body standing on the tile.
		[[nodiscard]] std::optional<std::uint32_t> place_herb_plant(std::int64_t map_id, int x, int y,
		                                                            std::int64_t gameobject_id);
		[[nodiscard]] herb_place_fn herb_placer(std::int64_t map_id);
		[[nodiscard]] herb_spawner* herb_spawner_of(std::int64_t map_id);
		// A gather start (object_interact_request on a herb plant): the A.4 gates in order, then the claim, the facing,
		// herb_gather_state started and the viewers' hold.
		void handle_herb_gather_start(client_session& session, const map_object_instance& plant, double now);
		// herb_gather_cancel_request: the gather in hand ends cancelled / none; dropped when none runs.
		void handle_herb_gather_cancel(client_session& session, const hb::shared::net::herb_gather_cancel_request& request);
		// Moved, attacked, cast, hit, died, warped, equipped, or clicked something else: cancelled / interrupted.
		void interrupt_gathering(client_session& session);
		// Ends the gather: herb_gather_state to the owner, a finish motion to its viewers, the claim released.
		void end_herb_gather(client_session& session, hb::shared::net::herb_gather_phase phase,
		                     hb::shared::net::herb_gather_end_reason reason, std::uint32_t item_id = 0,
		                     std::uint16_t qty = 0);
		// Completes every gather whose 2 s wait is over.
		void step_herb_gathering(double now);
		// One completion: the gates again, the roll, the yield, the skill, the plant used up and its respawn queued.
		void complete_herb_gather(client_session& session);
		// The plant's herb when `object_id` is a live plant of a spawner on the session's map, else nullptr.
		[[nodiscard]] const herb_definition* live_herb_of(const client_session& session, std::uint32_t object_id);
		// Whether another live session holds this plant's claim (a stale holder is cleared).
		[[nodiscard]] bool herb_claimed_by_other(herb_spawner& spawner, std::uint32_t object_id,
		                                         const client_session& session);
		// A4 gate 6: an equipped weapon (item_type 1) or tool (item_type 8); a shield is allowed.
		[[nodiscard]] bool herb_hands_busy(const client_session& session) const;
		// A4 gate 7: the bag takes `qty` of the item now (the shared bag-slot rule).
		[[nodiscard]] bool herb_yield_fits(const client_session& session, const item_definition& def, int qty) const;
		// Queues this player's motion for every viewer that knows the player (never the gatherer).
		void note_herb_motion(const client_session& gatherer, hb::shared::net::herb_motion_phase phase);
		// A holding gatherer just appeared to `observer`: its hold joins the observer's next bundle.
		void note_herb_motion_on_appear(client_session& observer, std::uint32_t subject_id);
		// One herb_gather_motions per viewer with pending entries (split at the u8 cap).
		void flush_herb_gather_motions();
		herb_ground m_herb_ground;                        // HB-0815: boot only
		std::vector<herb_map_settings> m_herb_settings;   // HB-0815: boot only
		std::vector<herb_spawner> m_herb_spawners;        // HB-0815: one per map with herbs, built in run()
		// The herb spawner's and the success roll's own rolls (HB-0815), apart so they never move m_roll's sequence.
		hb::shared::util::rng m_herb_roll;

		// --- placed objects (HB-0660; world_runtime_placed_objects.cpp) ---
		// A player-placed station: its owner, the placeable item it came from, and when it goes. Rows live in hb_player
		// placed_gameobjects; the 5 s tail after a replace or Despawn is memory only (row_id 0 then).
		struct placed_object_state
		{
			std::int64_t owner_character_id = 0;
			std::int64_t source_item_id = 0; // hb_world items(id) of the placeable (the one-per-owner key)
			std::int64_t map_id = 0;
			std::int64_t row_id = 0;         // placed_gameobjects.id; 0 once the row is gone
			double expires_at_seconds = 0.0; // monotonic, like every tick time
			bool in_tail = false;
		};
		// The life a replaced or despawned object keeps.
		static constexpr double placed_object_tail_seconds = 5.0;
		// Least gap between two accepted placements by one session: each runs a DB unit and a map restream.
		static constexpr double place_min_interval_seconds = 1.0;
		// The expiry sweep's cadence.
		static constexpr double placed_object_tick_seconds = 1.0;
		// HB-0670: true (and the refusal sent: placement_requires_profession, subject = the profession id) when the
		// placing item names a profession the character has not learned. GMs are NOT exempt unless they learned it.
		[[nodiscard]] bool refuse_unlearned_placement(client_session& session, const item_definition& def);
		// place_gameobject_request: the contract's validation order, the first failure answers.
		void handle_place_gameobject(client_session& session, const hb::shared::net::place_gameobject_request& request,
		                             double now);
		// despawn_placed_object_request: the owner sends the object into its tail; anything else is dropped.
		void handle_despawn_placed_object(client_session& session,
		                                  const hb::shared::net::despawn_placed_object_request& request, double now);
		// The refusal for putting `gameobject_id` at (x, y), or nullopt: not one of the 8 neighbours of the player's
		// tile (placement_not_adjacent), then unwalkable / dead_spot / a body, ground item, object or footprint on the
		// anchor or any footprint tile (placement_blocked).
		[[nodiscard]] std::optional<hb::shared::net::notice_code> placement_refusal(const client_session& session,
		                                                                           std::int64_t gameobject_id, int x,
		                                                                           int y) const;
		// Places the object and records it; the instance id, or nullopt when the tile is no longer free.
		[[nodiscard]] std::optional<std::uint32_t> spawn_placed_object(const placed_object_state& state,
		                                                               std::int64_t gameobject_id, int x, int y);
		// Cuts the object's timer to the tail (never extends a shorter one) and tells every viewer.
		void cut_placed_object_to_tail(std::uint32_t object_id, double now);
		// Despawns it: station windows on it end, the footprint is lifted, viewers see it vanish, its row goes.
		void remove_placed_object(std::uint32_t object_id);
		// The once-a-second sweep: objects past their time are removed.
		void tick_placed_objects(double now);
		// Boot: logs (as errors) every placeable item whose effect names no station type or a lifetime past the cap.
		void audit_placeable_items() const;
		// Boot: reads placed_gameobjects, drops the expired, spawns the rest (the owner may be offline).
		void load_placed_objects(hb::shared::db::database& player);
		// placed_object_lifetimes for these object ids, to one viewer / to everyone who knows them.
		void send_placed_lifetimes(client_session& viewer, const std::vector<std::uint32_t>& object_ids);
		void broadcast_placed_lifetimes(const std::vector<std::uint32_t>& object_ids);
		std::unordered_map<std::uint32_t, placed_object_state> m_placed_objects; // HB-0660, by instance id
		row_id_sequence m_placed_object_ids; // placed_gameobjects.id, MAX + 1 at boot
		double m_last_placed_tick_seconds = 0.0;

		// --- cooking at stations (HB-0661; world_runtime_cooking.cpp) ---
		// Reads hb_world recipes; a recipe above its profession's skill_max, or of an unknown profession, is a fault.
		void load_recipe_catalog(hb::shared::db::database& world);
		// The profession a station type serves (Cooking for a cooking station); 0 when none.
		[[nodiscard]] static std::int64_t station_profession_of(hb::shared::game::station_type station);
		// Opening a station's window: the profession must be learned (notice 49 otherwise). True when it may open.
		[[nodiscard]] bool station_open_allowed(client_session& session, const gameobject_definition& station);
		// cook_request: the gates, then the first craft starts (cook_progress started).
		void handle_cook_request(client_session& session, const hb::shared::net::cook_request& request, double now);
		// cook_cancel_request: the craft in hand stops, nothing consumed; the window stays open.
		void handle_cook_cancel(client_session& session, const hb::shared::net::cook_cancel_request& request);
		// Completes every craft whose wait is over: roll, consume, grant, gain, then the next craft or the end.
		void step_cooking(double now);
		// Ends the craft in hand (if any): cook_progress with `state` and, when given, the notice. Nothing consumed.
		void stop_cooking(client_session& session, hb::shared::net::cook_state state,
		                  std::optional<hb::shared::net::notice_code> notice);
		// A hit, an attack or a cast ends a station use: the craft stops (notice cook_interrupted) and the window closes.
		void interrupt_station_use(client_session& session);
		// Units of one item the bag holds (the bag only, not worn or stored).
		[[nodiscard]] static int bag_units_of(const client_session& session, std::int64_t item_id);
		// bag_units_of without a frozen whole copy (HB-0885): what a recipe may spend.
		[[nodiscard]] int usable_bag_units(const client_session& session, std::int64_t item_id) const;
		// Whether the bag takes a recipe's outputs now (each fits, and the new slots they need fit together).
		[[nodiscard]] bool recipe_outputs_fit(const client_session& session, const recipe_definition& recipe) const;
		// The first reason a craft of `recipe` cannot start or finish for this session, or nullopt.
		[[nodiscard]] std::optional<hb::shared::net::notice_code> cook_refusal(const client_session& session,
		                                                                      const recipe_definition& recipe) const;
		// One craft's inputs x1 leave the bag (the caller counted them), appended to `unit`. Cooking and brewing share it.
		void take_recipe_inputs(client_session& session, const recipe_definition& recipe,
		                        hb::shared::util::unix_seconds stamp, write_unit& unit);
		// One craft's outputs go into the bag (the caller checked the fit), appended to `unit`; counted as crafted.
		// HB-0885: `kind` (cooking or alchemy) is the provenance of every whole output, the recipe its reference.
		void grant_recipe_outputs(client_session& session, const recipe_definition& recipe,
		                          hb::shared::util::unix_seconds stamp, write_unit& unit, item_origin_kind kind);

		// --- alchemy (HB-0834; world_runtime_alchemy.cpp; alchemy_contracts.md A, C) ---
		// The boot cross-checks: a learn_recipe effect naming no private recipe refuses the boot (std::runtime_error);
		// logs the alchemy catalog line.
		void check_alchemy_catalog();
		// Restores the preloaded private book: ids the catalog lacks, or of a public recipe, are dropped (kept stored).
		void load_character_recipes(client_session& session, const std::vector<std::int64_t>& recipe_ids);
		[[nodiscard]] static bool knows_recipe(const client_session& session, std::int64_t recipe_id);
		// Known, or findable by experiment (discover / starter): what a brew and a probe may name.
		[[nodiscard]] static bool recipe_findable(const client_session& session, const recipe_definition& recipe);
		// Whether a profession has any private recipe (and so a book to send).
		[[nodiscard]] bool profession_has_private_recipes(std::int64_t profession_id) const;
		// Records `recipe_id` in the session and appends its character_recipes insert to `unit`.
		void record_recipe(client_session& session, std::int64_t recipe_id, std::int64_t learned_at, write_unit& unit);
		// Records every starter recipe of the profession the session lacks into `unit`. Returns how many.
		std::size_t record_missing_starters(client_session& session, std::int64_t profession_id, write_unit& unit);
		// World entry, after profession_skills: missing starters recorded, then known_recipes(sync) per learned
		// profession with private recipes.
		void send_recipe_books_on_entry(client_session& session);
		// The owner's complete private book of one profession (C.6 lists).
		[[nodiscard]] hb::shared::net::known_recipes build_known_recipes(const client_session& session,
		                                                               std::int64_t profession_id,
		                                                               hb::shared::net::recipe_learned_how how,
		                                                               std::int64_t learned_recipe_id) const;
		void send_known_recipes(client_session& session, std::int64_t profession_id,
		                        hb::shared::net::recipe_learned_how how, std::int64_t learned_recipe_id);
		// A bag use of an opens_alchemy item (C.1), ahead of the generic path; false for every other kind.
		bool open_alchemy_bowl(client_session& session, const hb::shared::net::inventory_item& item,
		                       const effect_definition& effect);
		// learn_recipe (C.5), from apply_item_effect: the recipe row joins `unit`, which spends the note. False when
		// refused (its notice sent): nothing recorded, nothing spent.
		[[nodiscard]] bool read_recipe_note(client_session& session, const effect_definition& effect, write_unit& unit);
		// Gate 1 (A.4): the bowl in the bag, firing opens_alchemy, not broken; nullptr otherwise.
		[[nodiscard]] const hb::shared::net::inventory_item* alchemy_bowl_of(client_session& session,
		                                                                    std::uint64_t row_id) const;
		// The notice of a brew refusal; the profession refusal names Alchemy (subject = the profession id).
		void send_brew_notice(client_session& session, hb::shared::net::notice_code code);
		// Gates 2, 4, 5 and 6 (A.4) for one brew of `recipe`, or nullopt.
		[[nodiscard]] std::optional<hb::shared::net::notice_code> brew_refusal(client_session& session,
		                                                                      const recipe_definition& recipe);
		// The probe's answer (C.3), types only, over what the bag holds. recipe_id is set for known.
		[[nodiscard]] hb::shared::net::brew_probe_result answer_brew_probe(
			client_session& session, const hb::shared::net::brew_probe_request& request) const;
		// brew_probe_request: gates 1-2, then answered now or when the 250 ms interval ends (latest wins).
		void handle_brew_probe(client_session& session, const hb::shared::net::brew_probe_request& request, double now);
		// Answers the probes waiting out their interval.
		void step_brew_probes(double now);
		// brew_request: the A.4 gates, then the first brew starts (brew_progress started).
		void handle_brew_request(client_session& session, const hb::shared::net::brew_request& request, double now);
		// brew_cancel_request: the brew in hand stops (cancelled / none), nothing consumed.
		void handle_brew_cancel(client_session& session, const hb::shared::net::brew_cancel_request& request);
		// Every interrupt_gathering site (C.4): the brew stops, cancelled / interrupted with notice 79.
		void interrupt_brewing(client_session& session);
		// Ends the brew in hand (if any): its notice (when given), then brew_progress cancelled with `reason`.
		void stop_brewing(client_session& session, hb::shared::net::brew_end_reason reason,
		                  std::optional<hb::shared::net::notice_code> notice);
		// Completes every brew whose wait is over.
		void step_brewing(double now);
		// One brew completing: gates again, roll, consume, grant, record a discovery, gain, then the next or the end.
		void complete_brew(client_session& session, const recipe_definition& recipe, double now);
		// The brew_progress of the job in hand; recipe_id is 0 while the recipe is unknown to the player.
		[[nodiscard]] static hb::shared::net::brew_progress brew_progress_of(const client_session& session,
		                                                                    const recipe_definition& recipe,
		                                                                    hb::shared::net::brew_state state);

		// --- fishing (HB-0715; world_runtime_fishing.cpp, rules in fishing_rules.h) ---
		// fishing_cast_request: the gates (a refusal answers a notice alone), then a recast ends the old line and the
		// new one starts (fishing_state accepted; viewers see a floating bobber).
		void handle_fishing_cast(client_session& session, const hb::shared::net::fishing_cast_request& request, double now);
		// fishing_strike_request: the pull's seq in time catches; any other issued seq spooks; a seq never issued is
		// dropped and logged.
		void handle_fishing_strike(client_session& session, const hb::shared::net::fishing_strike_request& request,
		                           double now);
		// fishing_cancel_request: the line comes in (cancelled/none).
		void handle_fishing_cancel(client_session& session, const hb::shared::net::fishing_cancel_request& request);
		// The tick: chance ticks, dips (each the pull with the chance), missed windows, and a rod that left the bag.
		void step_fishing(double now);
		// Moved, hit, swung, cast, died or warped: the line comes in as cancelled/interrupted. Nothing without a line.
		void interrupt_fishing(client_session& session);
		// Ends the line: fishing_state to the owner, a gone bobber to its viewers.
		void end_fishing(client_session& session, hb::shared::net::fishing_line_state state,
		                 hb::shared::net::fishing_end_reason reason, std::uint32_t item_id = 0);
		// The first reason a cast at this tile is refused, or nullopt. `rod` is the held rod or nullptr.
		[[nodiscard]] std::optional<hb::shared::net::notice_code> fishing_cast_refusal(
			const client_session& session, const hb::shared::net::inventory_item* rod, int tile_x, int tile_y) const;
		// The held rod: this row id, in the bag, of an item that serves Fishing; nullptr otherwise.
		[[nodiscard]] const hb::shared::net::inventory_item* fishing_rod_of(const client_session& session,
		                                                                   std::uint64_t row_id) const;
		// Whether the bag takes one of this fish now.
		[[nodiscard]] bool fish_fits_bag(const client_session& session, std::int64_t fish_item_id) const;
		// A station, object window or NPC conversation (a shop lives inside it) is open: no cast, and a line comes in.
		[[nodiscard]] static bool fishing_busy(const client_session& session);
		// Whether `seq` is one this session issued: non-zero and within issued_seq_window behind the newest, mod 2^16.
		[[nodiscard]] static bool fishing_seq_issued(const client_session& session, std::uint16_t seq);
		// The cast's bag gate, independent of the roll: whether any fish of the catch table could land now.
		[[nodiscard]] bool catch_table_fits_bag(const client_session& session) const;
		// The fish's difficulty, 0..100, from its value over the catch table's entries; 0 for an unknown fish.
		[[nodiscard]] int fishing_difficulty_of(std::int64_t fish_item_id) const;
		// One rarest-first roll of the catch table; nullopt when the table is missing, empty or every candidate fails.
		[[nodiscard]] std::optional<std::int64_t> roll_fishing_catch();
		// The next session-wide event_seq (never 0).
		[[nodiscard]] static std::uint16_t next_fishing_seq(client_session& session);
		void send_fishing_state(client_session& session, hb::shared::net::fishing_line_state state,
		                        hb::shared::net::fishing_end_reason reason, std::uint16_t event_seq,
		                        std::uint16_t window_ms, std::uint32_t item_id);
		// The fish goes into the bag (a bag that filled meanwhile loses it), the rod wears, the mastery may rise.
		void land_fishing_catch(client_session& session);
		// Queues this player's bobber state for every viewer that knows the player (never the owner).
		void note_bobber(const client_session& owner, hb::shared::net::fishing_bobber_state state);
		// A fishing player just appeared to `observer`: its bobber joins the observer's next bundle.
		void note_bobber_on_appear(client_session& observer, std::uint32_t subject_id);
		// One fishing_bobbers per viewer with pending entries (split at the u8 cap).
		void flush_fishing_bobbers();
		// One craft completing: roll, consume the inputs and grant the output (or lose the inputs), gain skill.
		void complete_cook_craft(client_session& session, const recipe_definition& recipe, double now);
		recipe_catalog m_recipes; // HB-0661; boot only

		// --- masteries (HB-0489; world_runtime_masteries.cpp) ---
		// The roster from the world-enter cache's masteries resource, read once at boot.
		void load_mastery_roster();
		[[nodiscard]] const hb::shared::net::mastery_cache_row* mastery_of(int mastery_id) const;
		// Restores the preloaded rows; a row whose mastery the roster lacks is kept in the table, warned about and not
		// served (player data is never destroyed for a content fault).
		void load_character_masteries(client_session& session, const std::vector<stored_mastery>& masteries);
		// The character's masteries, complete, to the owner alone (character_masteries).
		void send_character_masteries(client_session& session);
		// THE ONE WRITE PATH for a mastery value: clamps to 0..mastery_max, updates the session, queues the row's
		// upsert and re-sends the set at once (a debug grant). Gains go through raise_mastery. False for an unknown id.
		bool set_mastery(client_session& session, int mastery_id, int mastery, std::uint32_t progress);

		// --- mastery gain (HB-0490, skills plan sect. 7.8) ---
		// How a mastery is trained: hb_world masteries.gain_type.
		enum class mastery_gain_type : std::uint8_t
		{
			attack = 0,
			block = 1,
			magic_cast = 2,
			element_resist = 3,
			poison = 4,
		};
		// Units per event (7.8): a success, an attempt on a real target that failed; no real target is no call.
		static constexpr std::uint32_t mastery_units_success = 2;
		static constexpr std::uint32_t mastery_units_attempt = 1;
		// The curve: step n -> n+1 costs max(floor, ceil(top_step_cost * ((n+1)/curve_span)^curve_power)).
		static constexpr std::uint32_t mastery_step_cost_floor = 5;
		// HB-0645: the shared curve (shared/game/skill_curve.h) over the mastery span, progress in whole units.
		static constexpr hb::shared::game::skill_curve mastery_curve{
			.span = hb::shared::net::mastery_max, .step_cost_floor = mastery_step_cost_floor, .progress_scale = 1};
		// An unarmed swing's mastery; the rule lives in shared/game/swing_mastery.h, this keeps the short name here.
		static constexpr int hand_to_hand_mastery_id = hb::shared::game::hand_to_hand_mastery_id;
		// What one advance did: the new value and its carried-over progress.
		struct mastery_advance
		{
			int mastery = 0;
			std::uint32_t progress = 0;
		};
		// The units the step from `from_mastery` to from_mastery + 1 costs. Pure.
		[[nodiscard]] static std::uint32_t mastery_step_cost(int from_mastery, int top_step_cost);
		// Adds `units`, stepping while the progress covers the step and carrying the leftover; at mastery_max the
		// progress stops (held at 0). Pure.
		[[nodiscard]] static mastery_advance advance_mastery(int mastery, std::uint32_t progress, std::uint32_t units,
		                                                     int top_step_cost);
		// hb_world masteries.top_step_cost per id, read once at boot; a missing or non-positive cost refuses the boot.
		void load_mastery_step_costs(hb::shared::db::database& world);
		// The session's entry for a roster mastery, made (value 0, sorted in) when the character holds no row yet.
		static hb::shared::net::character_mastery_entry& held_mastery(client_session& session, int mastery_id);
		// THE ONE GAIN PATH (7.6): adds `units` to the owner's mastery on the 7.8 curve. Persist and send are bundled:
		// it only marks the session (flush_mastery_sends / take_mastery_progress). False for an unknown id or 0 units.
		bool raise_mastery(client_session& session, int mastery_id, std::uint32_t units);
		static constexpr int no_mastery = -1;  // mastery_for_gain found none
		static constexpr int any_element = -1; // mastery_for_gain: the gain is not matched on an element
		// The first mastery trained by `gain`, matched on `element` for an element resist (spells.element).
		[[nodiscard]] int mastery_for_gain(mastery_gain_type gain, int element = any_element) const;
		// The attack mastery of the worn melee weapon (items.mastery_id), Hand to hand when none is worn or it broke.
		[[nodiscard]] int melee_mastery_of(const client_session& session) const;
		// The worn melee weapon a swing uses (worn, unbroken, the shared swing pick), nullptr = bare hand.
		[[nodiscard]] const item_definition* swung_melee_weapon(const client_session& session) const;
		// HB-0774: a critical needs 100% in the mastery the swing trains - `bow`'s, else the worn melee weapon's (Hand
		// to hand bare-handed), the same pick as the hit ratio.
		[[nodiscard]] bool special_attack_mastery_full(const client_session& session, const item_definition* bow) const;
		// A mastery's value 0..100, 0 when not held (held_mastery inserts, so it cannot serve a const read).
		[[nodiscard]] int mastery_value(const client_session& session, int mastery_id) const;
		// The worn shield's definition, nullptr when none (item_sub_type::shield).
		[[nodiscard]] const item_definition* equipped_shield(const client_session& session) const;
		// A blow (melee or arrow) reaching a player: a shield worn earns its mastery a hit-through attempt.
		void note_blow_on_shield(client_session& victim);
		// An outcome of `element` that harmed a player (resisted or taken): its resist mastery gains.
		void note_spell_resist(client_session& victim, int element, bool resisted);
		// One 0x0205 per owner with a gain this pass (bundle-network-messages rule).
		void flush_mastery_sends();
		// HB-0335: one item_durability_update per owner per pass, however many wears it held.
		void flush_durability_sends();
		// Moves the marked rows into `unit` (save_player and the periodic flush).
		void take_mastery_progress(client_session& session, write_unit& unit);
		void flush_mastery_progress();
		// Whether the character has LEARNED this spell. Castability is derived on top of this at cast time and
		// is never stored - a stored flag is wrong the instant a stat moves through equipment.
		[[nodiscard]] bool knows_spell(const client_session& session, int spell_id) const;
		// Whether the character may cast this spell: learned, or granted by a worn item (HB-0643).
		[[nodiscard]] static bool has_spell(const client_session& session, int spell_id);
		// The spells the session's worn items grant, sorted and unique (HB-0643).
		[[nodiscard]] std::vector<int> worn_spell_grants(const client_session& session) const;
		// Rebuilds every entered grants_stale session's granted set; a change sends spell_grants and ends an armed
		// cast of a spell the character no longer has. On the 2 ms poll.
		void settle_spell_grants(double now);
		// The session's granted set as one spell_grants, to the owner.
		static void send_spell_grants(client_session& session);
		// Grants a spell: queues the row, adds it to the book, pushes spell_learned; never revokes (4.17). A
		// gold_cost > 0 charges in the SAME atomic unit (magic-shop.md sect. 8), inventory_update first.
		bool grant_spell(client_session& session, const spell_definition& spell, std::int64_t gold_cost);

		// Step 1, the arm: the aimless gates, then arm and broadcast spell_cast_begin; mana is spent at resolve.
		// An arm while armed replaces the old cast, cancelling it before any gate (spells.md 4.35d).
		void handle_spell_arm(client_session& session, const hb::shared::net::spell_arm_request& request,
		                      double now);
		// Step 2, the release: the aim-dependent gates (range and tile, no-damage zone, permission, success roll)
		// against the armed spell, then resolution at the wind-up's end. A mismatched id is dropped.
		void handle_spell_release(client_session& session,
		                          const hb::shared::net::spell_release_request& request, double now);
		// Resolves every RELEASED cast whose wind-up has elapsed (an armed one never expires, 4.35a); on the
		// network poll, since a tick's wait would be a visible hitch before the spell lands.
		void resolve_pending_casts(double now);
		// The one way a cast ends without firing: clears it and sends spell_cast_cancelled to the begin's audience.
		// `reason` only for world causes (4.35f: cast_interrupted); a no-op with nothing armed.
		void cancel_cast(client_session& session, std::optional<hb::shared::net::notice_code> reason, double now);
		// cancel_cast's state half: clears an armed cast and starts the post-action move hold at `now`. False (and
		// nothing touched) with nothing armed, so a re-arm over an empty slot starts no hold.
		static bool end_cast(client_session& session, double now);
		// The player let go of the aim (spell_cancel_request): cancels whatever THIS caster has armed, as a player
		// route (no notice). Nothing armed is a no-op, not an error - a right-click racing the resolution is innocent.
		void handle_spell_cancel(client_session& session, const hb::shared::net::spell_cancel_request& request,
		                         double now);
		// HB-0678, a GM's middle click: the Teleport spell's own cast (same resolve broadcast, same exact landing rule)
		// with no arm, wind-up, mana, cooldown or range, and no Magic gain. The role and the /teleport toggle are asked
		// on EVERY request; a refused one is dropped silently. A tile the spell's rule closes answers no_valid_target.
		void handle_gm_teleport(client_session& session, const hb::shared::net::gm_teleport_request& request);
		// A player's resolution: the aim tolerance, the mana fixed at the arm and the cooldown, spent once, then the
		// caster snapshot handed to schedule_spell_cast.
		void resolve_spell_cast(client_session& session, const spell_definition& spell, double now);
		// A player as the spell core reads it (resolve_spell_cast and the on-attack cast, HB-0630): stats are MAG,
		// and apply_worn_gear folds the worn on_cast gear and a complete set's magic bonus into the damage factor.
		[[nodiscard]] cast_caster player_cast_caster(const client_session& session, bool safe_attack, bool force_held,
		                                             bool apply_worn_gear) const;
		// The stat gate a player's cast must pass (INT, level, SPI, in stat_gate_notice's order): the unmet code, or
		// nullopt. Shared by a released cast and the on-attack cast (HB-0630).
		[[nodiscard]] std::optional<hb::shared::net::notice_code> cast_stat_gate(const client_session& session,
		                                                                        const spell_definition& spell) const;
		// A release's gates on its aim (7b-8e): safe-mode fields, the named target's permission, the bag for grants,
		// one ward at a time, summon room and a teleport's tile. The refusal code, or nullopt. Shared with the
		// on-attack bolt (HB-0630) so the swing and the cast it fires judge a target alike.
		[[nodiscard]] std::optional<hb::shared::net::notice_code> release_target_refusal(
			client_session& session, const spell_definition& spell, const client_session* target_player,
			const npc* target_npc, bool entity_aimed, int aim_x, int aim_y, bool safe_attack, bool force_held, double now);
		// HB-0630: the castable spell of the swung weapon's cast_on_attack effect (worn, unbroken, in a melee weapon
		// slot), or nullptr.
		[[nodiscard]] const spell_definition* on_attack_spell_of(const client_session& session) const;
		// The swung weapon's cast_on_attack effect row (worn, unbroken, melee weapon slot), or nullptr.
		[[nodiscard]] const effect_definition* on_attack_effect_of(const client_session& session) const;
		// The worn row of that weapon (equipped, unbroken, melee weapon slot, carrying cast_on_attack), or nullptr.
		[[nodiscard]] const hb::shared::net::inventory_item* on_attack_staff_of(const client_session& session) const;
		// The mana one bolt swing costs this wielder: the effect's mana_cost less the worn mana save; 0 with no effect.
		[[nodiscard]] int on_attack_bolt_mana(const client_session& session) const;
		// The bolt a swing chose (HB-0630): the spell, the mana it will pay when it fires, and the staff that swung.
		struct on_attack_bolt
		{
			const spell_definition* spell = nullptr;
			int mana_cost = 0;
			std::uint64_t staff_row_id = 0;
		};
		// HB-0630 (user, 2026-10-18): melee counts only when the spell cannot be cast. The bolt replaces the blow when
		// every cast gate passes - the stat gate, silence, the zone rule, mana, the target gates and the chance;
		// otherwise the swing is a plain melee hit (nullopt). Draws the roll, if any.
		[[nodiscard]] std::optional<on_attack_bolt> choose_on_attack_bolt(client_session& session,
		                                                                  const client_session* target_player,
		                                                                  const npc* target_npc, bool safe_attack,
		                                                                  bool force_held, double now);
		// The swing's one bolt decision: none for a harmless swing (peace, a no-damage zone), else the chooser's.
		[[nodiscard]] std::optional<on_attack_bolt> bolt_for_swing(client_session& session, bool peace_attack,
		                                                           client_session* target_player, npc* target_npc,
		                                                           const hb::shared::game::entity& target,
		                                                           bool safe_attack, bool force_held, double now);
		// The mana a cast actually pays: never negative, and nothing under unlimited_mana (HB-0568). Released and
		// on-attack casts alike.
		[[nodiscard]] int payable_mana(int cost) const;
		// The cast and mana gates a bolt must pass at the struck target (no roll): shared by the choice at the swing and
		// the re-check when it fires, so the two never disagree.
		[[nodiscard]] bool bolt_gates_pass(client_session& session, const spell_definition& spell, int mana_cost,
		                                   const client_session* target_player, const npc* target_npc, bool safe_attack,
		                                   bool force_held, double now);
		// Pays the bolt's mana and schedules it from the wielder at the target's tile, every gate already passed. No
		// wind-up or cooldown; trains Magic and earns a kill's exp like any cast.
		void fire_on_attack_cast(client_session& session, const spell_definition& spell, int mana_cost,
		                         const hb::shared::game::entity& target, bool safe_attack, bool force_held, double now);
		// When the bolt leaves the staff, as a fraction of the swing (combat.attack_swing_ms, the length the client times
		// its attack animation to): 1.0 = the final frame (user, 2026-10-18: "closer to the last frame"). Tunable; the
		// blow's impact sits at hb::shared::game::attack_impact_fraction (0.45).
		static constexpr double on_attack_bolt_swing_fraction = 1.0;
		// The ms a spell's beat takes to reach a tile reach_tiles (Chebyshev) from its caster: reach x beat_step_ms, the
		// offset its wire beat carries and the client draws the bolt by. The schedule and the on-attack bolt both use it.
		[[nodiscard]] static int spell_travel_ms(const spell_definition& spell, int reach_tiles);
		// When a staff's bolt leaves after the swing starts (HB-0630): early enough to land by the swing's end (its end
		// point less the bolt's travel to the target), never before the blow connects (attack_impact_fraction), never
		// after the end point (the fraction above, capped at the swing floor). Seconds; a slow swing (HB-0775) moves
		// both points by its longer wind-up.
		[[nodiscard]] double on_attack_bolt_delay_seconds(const spell_definition& spell, int reach_tiles,
		                                                  double swing_floor_seconds, int slow_pct,
		                                                  int haste_pct = no_swing_haste_pct) const;
		// The on-attack cast's chance: the spell's casting chance once one exists; every cast succeeds today.
		static constexpr int on_attack_cast_chance_percent = 100;
		// The user's rule (2026-10-18): a battle staff's critical reaches this far and adds no damage. It overrides the
		// bolt spell's own cast range, which the on-attack bolt never checks.
		static constexpr int battle_staff_critical_reach_tiles = 5;
		// PM default pending the user (2026-10-18): the staff's reach needs the bolt; a critical that falls back to
		// melee takes crit_attack_range. false = every staff critical reaches battle_staff_critical_reach_tiles.
		static constexpr bool battle_staff_reach_needs_bolt = true;
		// The user's switch (2026-10-18): does the on-attack cast take the wielder's worn magic gear and set bonus?
		static constexpr bool on_attack_cast_applies_worn_gear = true;
		// THE CASTER-FREE SPELL CORE (HB-0395): turns the outcome set into a beat SCHEDULE and sends one
		// spell_cast_resolved. Nothing is applied here (4.4a) but retarget_each_tick = 0 casts, drained at once.
		// `placing_player` is the player a place_field outcome needs; a creature's cast passes nullptr and places none.
		void schedule_spell_cast(const cast_caster& caster, client_session* placing_player,
		                         const spell_definition& spell, int aim_x, int aim_y, std::uint32_t cast_id,
		                         std::string_view aim_note, double now);
		// A CREATURE'S CAST (HB-0395): the spell's mana from the creature's own pool, its outcomes at their base
		// magnitudes, no hit roll, and `rule` deciding whom it harms; the spell packets name the creature's ucid as
		// the caster. A dead caster still casts (a death blast). False, nothing spent, when it cannot pay or the aim
		// is out of the spell's range.
		bool resolve_creature_cast(npc& caster, const spell_definition& spell, int aim_x, int aim_y,
		                           cast_target_rule rule, double now);
		// A creature cast aimed at a mark: it faces the mark and takes a swing's cadence; `shown` also sends the
		// swing's motion (attack_delivery spell, HB-0401) before the spell's packets. No mark: a cast with no swing (a
		// death blast).
		struct creature_cast_swing
		{
			const hb::shared::game::entity* mark = nullptr;
			bool shown = false;
		};
		// The same cast saying why it did not go: out of range, or unaffordable at the cost creature_spell_cost left.
		[[nodiscard]] std::optional<scripts::cast_refusal> try_creature_cast(npc& caster, const spell_definition& spell,
		                                                                     int aim_x, int aim_y, cast_target_rule rule,
		                                                                     double now,
		                                                                     const creature_cast_swing& swing);
		// May this creature's cast reach this victim? A harm lands by its target rule (never on a keeper); a boon lands
		// on everyone under `everyone` and on what the caster would not attack under `faction`. Under `faction` the
		// one it is fighting back against (its target, of its own side or not) is fair game, splash included.
		[[nodiscard]] bool creature_cast_reaches(const pending_cast& pending, bool harms,
		                                         const client_session* victim_player, const npc* victim_npc,
		                                         double now) const;
		// Outcome kinds only a player caster can perform (a theft, a summon, a resurrection, a scan): a creature's
		// cast skips them, noted.
		[[nodiscard]] static bool outcome_needs_player_caster(int kind);
		// Per-poll sweep of the beat schedules: fire every application whose offset has elapsed, then retire a
		// cast whose last beat has landed (or whose player caster went away) with its one resolution record.
		void advance_pending_casts(double now);
		// ONE application: whoever is on this tile NOW, under the gates and the per-target caps that live on the
		// pending cast. `caster` is the player caster looked up fresh for exactly this call (never stored), or
		// nullptr for a creature's cast.
		void apply_spell_beat(pending_cast& pending, const scheduled_application& application,
		                      client_session* caster, double now);
		// Append one line to the cast's resolution record, capped at spell_debug_max_victim_notes - the
		// shared body behind apply_spell_beat's local note_victim lambda and every outcome resolver below it.
		void note_victim(pending_cast& pending, const std::string& note);
		// The shared body behind both note_victim overloads - the cast path's is pending_cast's own three
		// fields, the field-tick path's (below) are apply_field_cell_tick's locals of the same shape.
		void note_victim(std::string& victim_notes, int& notes_kept, int& notes_dropped, const std::string& note);
		// --- apply_spell_beat's outcome-kind resolvers, one per switch case - each takes exactly the state its
		// own kind reads, in the same names apply_spell_beat holds them under. ---
		void resolve_damage_outcome(pending_cast& pending, const scheduled_application& application,
		                            client_session* caster, const spell_definition& spell,
		                            const spell_outcome_def& outcome, client_session* victim_player,
		                            npc* victim_npc, std::uint32_t victim_id, std::uint32_t caster_id,
		                            const std::string& label, bool resisted, double occupancy_share, double now);
		void resolve_heal_outcome(pending_cast& pending, const scheduled_application& application,
		                         client_session* caster, const spell_definition& spell,
		                         const spell_outcome_def& outcome, client_session* victim_player,
		                         npc* victim_npc, std::uint32_t victim_id, std::uint32_t caster_id,
		                         const std::string& label, bool resisted, double occupancy_share, double now);
		void resolve_apply_status_outcome(pending_cast& pending, const scheduled_application& application,
		                                  client_session* caster, const spell_definition& spell,
		                                  const spell_outcome_def& outcome, client_session* victim_player,
		                                  npc* victim_npc, std::uint32_t victim_id, std::uint32_t caster_id,
		                                  const std::string& label, bool resisted, double occupancy_share,
		                                  double now);
		void resolve_remove_status_outcome(pending_cast& pending, const scheduled_application& application,
		                                   const spell_definition& spell, const spell_outcome_def& outcome,
		                                   client_session* victim_player, npc* victim_npc,
		                                   std::uint32_t victim_id, std::uint32_t caster_id,
		                                   const std::string& label, bool resisted, double now);
		// Removes every live instance of one status; true when anything was removed. Called through end_statuses.
		static bool erase_status(std::vector<active_status>& statuses, int status_effect_id);
		void resolve_restore_pool_outcome(pending_cast& pending, const scheduled_application& application,
		                                  client_session* caster, const spell_definition& spell,
		                                  const spell_outcome_def& outcome, client_session* victim_player,
		                                  npc* victim_npc, std::uint32_t victim_id, std::uint32_t caster_id,
		                                  const std::string& label, bool resisted, bool on_logical_tile,
		                                  double now);
		void resolve_drain_pool_outcome(pending_cast& pending, const scheduled_application& application,
		                                const spell_definition& spell, const spell_outcome_def& outcome,
		                                client_session* victim_player, npc* victim_npc,
		                                std::uint32_t victim_id, std::uint32_t caster_id,
		                                const std::string& label, bool resisted, double occupancy_share);
		void resolve_teleport_outcome(pending_cast& pending, const scheduled_application& application,
		                              const spell_definition& spell, client_session* victim_player,
		                              std::uint32_t victim_id, std::uint32_t caster_id, const std::string& label,
		                              bool resisted, bool on_logical_tile);
		// Teleport (HB-0411): moves the CASTER to pending.aim_x/aim_y on the cast's map, exactly there or not at all.
		void resolve_teleport_to_aim_outcome(pending_cast& pending, client_session& caster, const std::string& label);
		void resolve_scan_vitals_outcome(pending_cast& pending, const scheduled_application& application,
		                                 client_session& caster, const spell_definition& spell,
		                                 client_session* victim_player, npc* victim_npc, std::uint32_t victim_id,
		                                 std::uint32_t caster_id, const std::string& label, bool resisted);
		void resolve_damage_durability_outcome(pending_cast& pending, const scheduled_application& application,
		                                       const spell_definition& spell, const spell_outcome_def& outcome,
		                                       client_session* victim_player, std::uint32_t victim_id,
		                                       std::uint32_t caster_id, const std::string& label, bool resisted,
		                                       bool on_logical_tile);
		// HB-0885: a spell-made item's provenance: the spell, and its caster when a player cast it.
		[[nodiscard]] item_creation spell_item_creation(const pending_cast& pending);
		void resolve_create_item_grant_outcome(pending_cast& pending, const scheduled_application& application,
		                                       const spell_definition& spell, const spell_outcome_def& outcome,
		                                       client_session* victim_player, std::uint32_t victim_id,
		                                       std::uint32_t caster_id, const std::string& label, bool resisted,
		                                       bool on_logical_tile);
		// Everyone on (x, y) now, each with the share of them there (zero shares skipped). Skips the dead, so
		// resurrect uses dead_player_at instead.
		void collect_tile_occupants(std::int64_t map_id, int x, int y, double now,
		                            std::vector<tile_occupancy>& occupants);
		// The dead player lying on (x, y), or nullptr: collect_tile_occupants' mirror for resurrect, tile-based like
		// every footprint (spells.md 4.56). A corpse never straddles, so there is one at most.
		[[nodiscard]] client_session* dead_player_at(std::int64_t map_id, int x, int y);

		// --- SUMMON CREATURE (#31; spells.md 4.50 item 7) ---

		// Places one conjured creature near the caster (never the aim) with the caster's faction, or returns nullptr
		// and why in `note`. A pet since 2026-09-08 (owner link, follow, target inheritance); its kills pay nobody.
		npc* summon_creature(const client_session& caster, const spell_outcome_def& outcome, std::int64_t map_id,
		                     double now, std::string& note);
		// --- where a conjured body goes (user, 2026-09-08) ---

		// Rings out from the origin by Chebyshev distance to the first tile `is_free` accepts; ring 0, the
		// summoner's own tile, is never tested. A fixed order, so the boxed-in self-test is pinnable.
		[[nodiscard]] static bool find_free_tile_near(int origin_x, int origin_y, int radius,
		                                              const std::function<bool(int, int)>& is_free, int& out_x,
		                                              int& out_y);
		// The placement rule (no two players on one tile) for every path that puts a player on a tile: (x, y) if
		// free, else find_free_tile_near; false, outputs untouched, when nothing within radius is.
		[[nodiscard]] static bool resolve_landing_tile(int x, int y, int radius,
		                                               const std::function<bool(int, int)>& is_free,
		                                               int& out_x, int& out_y);
		// True when any outcome of the spell summons a creature.
		[[nodiscard]] static bool spell_summons(const spell_definition& spell);
		// A summon spell on a map already at its creature_limit: refused at the release, like a boxed-in caster.
		[[nodiscard]] bool summon_map_full(const client_session& caster, const spell_definition& spell) const;
		// The cast gate for a summon's placement: true when the spell summons and the caster has nowhere to put
		// it, refused before the mana rather than spending it on nothing.
		[[nodiscard]] bool summon_placement_blocked(const client_session& caster,
		                                            const spell_definition& spell) const;
		// This character's live summons, counted from m_npcs (never persisted); keyed on the character, the durable
		// identity, since a login mints a new object id.
		[[nodiscard]] int live_summon_count(std::int64_t caster_character_id) const;
		// The live session of a character id, or nullptr; a summon re-resolves its owner this way every decision
		// tick, since the owner may relog under a new object id.
		[[nodiscard]] client_session* find_session_by_character(std::int64_t character_id);

		// --- the pet rules, each pure so it is pinned without a world ---

		// What a following summon should do this decision tick, named because "stay" and "owner gone" both mean
		// do not close, and the second changes the creature for the rest of its life.
		enum class follow_intent
		{
			orphaned, // no summoner in this world on this map: stop being a pet (see decide_npc)
			hold,     // within the heel distance - stand and let them come to you
			close,    // the gap opened past the heel distance - path toward them
		};
		[[nodiscard]] static follow_intent summon_follow_intent(bool owner_present, int gap_to_owner,
		                                                        int follow_distance);
		// How many steps of a path to the owner's tile a follower keeps: the tail is dropped so it stops
		// follow_distance short, which also works around a corner.
		[[nodiscard]] static std::size_t follow_path_keep(std::size_t path_length, int follow_distance);

		// --- the leash (HB-0265, HB-0272, HB-0273) ---

		// THE one way a creature takes a target: it stamps the point of contact, the tile the creature stands
		// on, which the leash is measured from, and ends a leash pull. Acquisition, retaliation and a summon's
		// inheritance all call it.
		static void take_target(npc& subject, std::uint32_t target_id);
		// A RE-TARGET MID-CHASE (HB-0395): the new target, re-planned toward, with the point of contact and the
		// give-up clock kept, so a switch cannot drag a creature off its post or keep a stuck chase alive. A creature
		// not chasing takes the target fresh (take_target).
		static void switch_target(npc& subject, std::uint32_t target_id);
		// ONE test, asked when a chase is judged and when a target is acquired, so a creature never acquires
		// what it would drop at its next decision. The anchor is the point of contact (at an acquisition, the
		// tile the creature stands on), or the summoner for a summon whose owner is present (an orphan is an
		// ordinary creature: decide_npc's orphan rule). A leash of creature_template::chase_unlimited (-1) holds
		// for everything: no target is beyond it, no creature strays.
		struct leash_verdict
		{
			bool target_beyond = false; // the target stands past the leash (asked of a pet's leash only)
			bool we_strayed = false;    // the creature itself stands past it

			[[nodiscard]] bool holds() const { return !target_beyond && !we_strayed; }
		};
		[[nodiscard]] static leash_verdict judge_leash(hb::shared::game::tile_coord anchor, int leash_tiles,
		                                               hb::shared::game::tile_coord here,
		                                               hb::shared::game::tile_coord target, leash_measure measure);
		// The leash a creature is on at this decision: the summoner's tile and summon_leash_tiles for a pet
		// whose owner is present, its own point of contact and chase distance for anything else.
		struct chase_leash
		{
			hb::shared::game::tile_coord anchor;
			int tiles = 0;
			leash_measure measure = leash_measure::creature;
			bool to_owner = false;
		};
		[[nodiscard]] chase_leash leash_of(const npc& subject, const client_session* present_owner) const;

		// --- the leash pull (HB-0272; user, 2026-10-01) ---

		// May this creature acquire a target now? Not while its leash has pulled it: it ignores every target
		// until it is back in its wander range.
		[[nodiscard]] static bool may_acquire(const npc& subject);
		// Is it back? Within wander_radius of its own spawn tile; with no wander radius, on that tile - or
		// standing beside it because another body holds it (HB-0274).
		[[nodiscard]] static bool leash_return_done(const npc& subject);
		// The SPAWN leash, a second measurement beside judge_leash: is a striker within chase_distance of the
		// creature's own spawn tile? A striker with no tile on its map (gone, elsewhere) is not; no leash holds
		// for everyone.
		[[nodiscard]] static bool within_spawn_leash(const npc& subject,
		                                             std::optional<hb::shared::game::tile_coord> striker);
		// Does a leash-pulled creature evade this harmful strike? Yes when the striker is outside its spawn
		// leash: no damage, flinch, status, retaliation or inheritance. Logs the first evade per striker per
		// return. Every harmful route to a creature asks here.
		[[nodiscard]] bool strike_evaded(npc& victim, std::uint32_t source_id);
		// The evaded word for a spell, field or status tick: a spell_hit with result evaded and no payload.
		void announce_evaded(std::uint32_t cast_id, std::uint32_t caster_id, std::uint32_t target_id, int spell_id,
		                     int element, bool direct);

		// Must a chasing creature search for a path at this decision (HB-0266)? Only when it holds no plan for
		// this target on this tile, or its path ran out somewhere the last search did not start from. A blocked
		// step throws the plan away (tick_npcs), which answers yes here.
		[[nodiscard]] static bool chase_replan_due(const npc& subject, hb::shared::game::tile_coord here,
		                                           hb::shared::game::tile_coord target);

		// --- why a chase ends (.claude/design/plans/partial/spells.md 4.67) ---

		// Six reasons and one exit, named so the log tells them apart. Pure so the precedence is pinned: a GONE
		// target is reported gone even if it was concealed a moment earlier.
		enum class chase_drop_reason
		{
			keep,        // nothing has changed: still chasing
			target_lost, // gone, dead, or on another map
			concealed,   // it is still there, we simply cannot see it any more (Invisibility, #32)
			leashed,     // the target stands beyond the leash to our summoner (a pet only, since HB-0273)
			strayed,     // WE have gone beyond it
			gave_up,     // the terrain offers no path and nothing changed for the whole give-up window (HB-0278)
		};
		[[nodiscard]] static chase_drop_reason resolve_chase_drop(bool target_ok, bool target_concealed,
		                                                          bool target_leashed, bool we_strayed,
		                                                          bool stalled);
		// The drop and a death spell's rule as the hook structs carry them (HB-0395).
		[[nodiscard]] static scripts::disengage_reason disengage_reason_of(chase_drop_reason drop);
		[[nodiscard]] static cast_target_rule cast_rule_of(scripts::spell_hits hits);

		// --- the give-up (HB-0278; user, 2026-10-01) ---

		// Does the TERRAIN offer this chase a path to its target? The verdict of its last chase search, which
		// ignores bodies: it reached the target's tile, or stopped short of it (water, walls, or a way round
		// too long for the node budget). Kept away by creatures or players alone, the answer is yes.
		[[nodiscard]] static bool terrain_offers_path(const npc& subject);
		// Did this path search arrive on its goal, and not on the nearest tile it could reach?
		[[nodiscard]] static bool path_reaches(const std::vector<hb::shared::game::tile_coord>& path,
		                                       hb::shared::game::tile_coord goal);
		// A decision's reading of the clock, which runs only while the terrain offers no path: with one, every
		// decision is progress and the window starts over. Without one, progress is standing nearer the target
		// than this chase has stood before, or within reach of it; a step of the chase (tick_npcs) and an
		// attempted strike (begin_creature_swing) are the other two kinds. While a status roots the creature
		// the clock is paused: the stretch since the last decision is not counted. `reach` is reach_of's answer.
		static void judge_chase_progress(npc& subject, int gap, int reach, bool rooted, double now);
		// Has this chase gone the whole give-up window with no progress?
		[[nodiscard]] static bool chase_stalled(const npc& subject, double now, double give_up_seconds);
		// Is this the target it gave up on, still inside its ignore time? Asked by acquisition only: a blow from
		// that target is answered as any blow is.
		[[nodiscard]] static bool target_ignored(const npc& subject, std::uint32_t target_id, double now);
		// Home again after a give-up outside its wander range: the ignore is over before its time.
		static void end_ignore_at_home(npc& subject);
		// THE one answer to "does this drop start a leash pull". The leash and a give-up pull only outside the
		// wander range - inside it there is nowhere to go back to; a pet leashed to its owner heels instead.
		[[nodiscard]] static bool drop_pulls_leash(chase_drop_reason drop, const npc& subject, bool leashed_to_owner);

		// --- target inheritance (*"should attack what the summoner attacks"*) ---

		// Why a summon did or did not adopt what its owner just touched: five causes a bool would hide.
		enum class inherit_verdict
		{
			accept,           // take it
			not_my_summoner,  // this summon belongs to somebody else
			owner_is_target,  // the owner hurt themselves (their own field, a self-cast): never turn on them
			sibling_is_target,// the target is another summon of the SAME owner: never turn on a littermate
			too_soon,         // combat.spells.summon_retarget_delay_ms has not elapsed since the last inherit
			defense_disabled, // a defensive inherit while combat.spells.summon_defends_summoner is off
		};
		// Pure, over ids alone, so the whole truth table is drivable. `target_owner_character` is the target's
		// owner when it is itself a summon, 0 otherwise - what makes the sibling refusal decidable here.
		[[nodiscard]] static inherit_verdict summon_inherit_verdict(std::int64_t summon_owner_character,
		                                                            std::int64_t engager_character,
		                                                            std::uint32_t target_id,
		                                                            std::uint32_t engager_object_id,
		                                                            std::int64_t target_owner_character,
		                                                            bool defensive, bool defends_enabled,
		                                                            double now, double next_inherit_time);
		// Hands every live summon of `owner` the target it just engaged (`defensive`: that entity attacked the
		// owner). Both apply_health_delta overloads call it, so every kind of blow inherits by one rule.
		void summons_engage(const client_session& owner, std::uint32_t target_id, bool defensive, double now);
		// A summon on the tile its owner is stepping to gets a one-tile path off it; the step itself stays refused
		// (one body per tile), so the owner's retry succeeds rather than being walled in.
		void nudge_summon_aside(const client_session& owner, int x, int y, double now);

		// --- RESURRECTION (#94; spells.md 4.50 item 8) ---

		// May this caster raise this body? Pure, since a resurrection that silently does nothing looks, in play,
		// exactly like one never cast.
		[[nodiscard]] static bool may_resurrect(std::uint32_t caster_id, std::int64_t caster_map,
		                                        std::uint32_t target_id, std::int64_t target_map,
		                                        bool target_dead, bool target_entered);
		// Stamps the offer on the dead player's session and sends resurrect_offer to them alone; a newer offer
		// replaces the old, so one cast cannot lock a body.
		void offer_resurrection(client_session& target, const client_session& caster, double now);
		// Re-validates the standing offer (none means a forged reply, dropped as in 1999) and raises the player
		// where they lie; false, offer spent and still dead, when every nearby tile is held.
		bool accept_resurrection(client_session& target, double now);
		// The resurrect_answer arm: yes accepts, no clears; an answer with no standing offer is dropped and logged.
		// Not gated on `dead`: a player revived while prompted is stale, not forged.
		void handle_resurrect_answer(client_session& target, const hb::shared::net::resurrect_answer& answer,
		                             double now);
		// Raises a dead player on their death tile (never the recall point, not at full hp - unlike revive_player).
		// False, still dead, when that tile and all within tile_recovery_radius_tiles are held.
		[[nodiscard]] bool revive_player_in_place(client_session& session, double now);
		// Per-tick sweep: lapse offers whose window has closed. Silent - nothing was spent by the person who
		// did not answer.
		void expire_resurrect_offers(double now);

		// --- SCAN (#67; spells.md 4.60) ---

		// Answers the CASTER alone with an entity's hp and mp (1999's split, Game.cpp:19379-19398); the name rides
		// raw and the client builds the sentence from lang.json.
		void send_scan_result(client_session& caster, std::uint32_t target_id, const std::string& target_name,
		                      int hp, int max_hp, int mp, int max_mp);
		// How much of an entity mid-step is on (x, y) at `now` (spells.md 4.4b): p on the destination, 1 - p on
		// the origin, 0 elsewhere; a settled entity is wholly on its destination.
		[[nodiscard]] static double step_occupancy(int dest_x, int dest_y, int from_x, int from_y, double started,
		                                           double ends, int x, int y, double now);
		// The anti-speedhack budget's one line of arithmetic: where the budget stands after charging a step at
		// `now`, never further back than move_burst_steps floors behind real time.
		[[nodiscard]] static double advance_move_budget(double ready_at, double now, double floor_seconds);
		// The release roll's success chance in percent for a caster's INT. 100 for every INT while magic failure is
		// unbuilt; pure, so the self-test pins it.
		[[nodiscard]] static int spell_success_chance(int intelligence);
		// The cast gate's stat backstop as a pure verdict: the FIRST failed requirement, INT -> level -> SPI (see
		// the caller's gate 4), or nullopt. The order is the rule, so it is testable.
		[[nodiscard]] static std::optional<hb::shared::net::notice_code> stat_gate_notice(
			int intelligence, int level, int spirit, int required_int, int required_level, int required_spirit);
		// Is this item WORN: equipped and not broken (the rule the combat profile states)? A bag copy never counts.
		[[nodiscard]] static bool wears_item(const std::vector<hb::shared::net::inventory_item>& inventory, int item_id);
		// The item gate (spells.required_item_id, HB-0388): open when the spell names none or its item is worn. Asked
		// at arm, release and resolve, so a cast never resolves - or pays - without the item in hand.
		[[nodiscard]] static bool spell_item_gate_open(const spell_definition& spell,
		                                               const std::vector<hb::shared::net::inventory_item>& inventory);
		// The hand rule (spells.requires_wand; 1999 Game.cpp:17586, shared/game/caster_gear.h): open when the spell
		// does not ask, or every equipped item - broken ones included - leaves the hands free but for a wand.
		[[nodiscard]] static bool spell_hands_gate_open(const spell_definition& spell,
		                                                const std::vector<hb::shared::net::inventory_item>& inventory,
		                                                const item_service& items);
		// What the worn, unbroken items' on_cast effects do to a cast (HB-0388): the summed mana save, capped, and
		// the magic damage factor, a product of every bonus and penalty. Bag and stored items never count.
		struct worn_cast_gear
		{
			int mana_save_pct = hb::shared::game::mana_save_pct_none;
			double magic_damage_factor = hb::shared::game::magic_damage_factor_normal;
		};
		[[nodiscard]] static worn_cast_gear worn_cast_gear_of(
			const std::vector<hb::shared::net::inventory_item>& inventory, const item_service& items);
		// The mana this cast costs its caster: spells.mana_cost less the worn mana save (1999 rounding).
		[[nodiscard]] int cast_mana_cost(const client_session& session, const spell_definition& spell) const;
		// A base mana cost less the worn mana save (1999 rounding): a spell's, or an on-attack bolt's (HB-0630).
		[[nodiscard]] int mana_cost_after_worn_save(const client_session& session, int base_cost) const;
		// Pays a cast's mana, never below 0, and streams the new pool: a released cast and an on-attack bolt alike.
		void spend_cast_mana(client_session& session, int cost);
		// Everything the magic shop's learn gate decides on, gathered by handle_spell_learn so the decision
		// itself needs no session, no shop and no world.
		struct spell_learn_gate_input
		{
			bool shop_open = false;     // a spell shop is open with the named NPC and the player is still in range
			bool sold_here = false;     // that shop lists the spell (false for a spell id the catalog lacks)
			bool known = false;         // the spell is already in the character's book
			bool for_sale = false;      // spells.buyable
			int intelligence = 0;       // session.stats.intelligence - the value the cast gate reads
			int required_int = 0;
			int spirit = 0;             // session.stats.spirit
			int required_spirit = 0;
			std::int64_t gold = 0;      // player_gold
			std::int64_t price = 0;     // spells.learn_cost
		};
		// The magic shop's learn gate (magic-shop.md sect. 8): the first of not_available, already_known,
		// not_for_sale, int_too_low, spirit_too_low, not_enough_gold - stats before gold, unlike 1999.
		[[nodiscard]] static hb::shared::game::spell_learn_result spell_learn_gate(const spell_learn_gate_input& input);

	public:
#ifdef DEF_CLAUDE_TESTING
		// Self-test of the beat occupancy rule (spells.md 4.4b): the four cases and the sum-to-one property are the
		// graze's safety argument, pinned rather than re-argued from play.
		[[nodiscard]] static bool self_test_step_occupancy();
		// Self-test of the anti-speedhack budget, where both failures are quiet: an honest run never refused, a
		// post-stall burst accepted up to the allowance, a flood held to the floor, a slow stretching all of it.
		[[nodiscard]] static bool self_test_move_rate_budget();
		// HB-0591: stance switches at will - staggered, mid-swing - and a flood of requests ends at the last one.
		[[nodiscard]] static bool self_test_stance_change_at_will();
		// The weighted pick-one checked exhaustively at its boundaries, since an off-by-one still looks plausible
		// over a few Create Food casts.
		[[nodiscard]] static bool self_test_roll_group_pick();
		// MULTI-STRIKE's invariants (spells.md 4.48): the splash is CLIPPED to the scatter square and overlaps
		// are NOT deduplicated; also is_multi_strike()'s truth table (every existing row unchanged).
		[[nodiscard]] static bool self_test_multi_strike_footprint();
		// The corridor's per-step footprint, the splash square unioned with the 1999 plus: splash 0 keeps the old
		// tiles in the old order, and a union rather than an addition keeps the spine's tiles from doubling.
		[[nodiscard]] static bool self_test_line_splash_footprint();
		// The splash percentage (spell_outcomes.splash_damage_pct): 100 returns the roll untouched, a non-zero
		// percentage never rounds a real splash to 0, and 0 means no splash at all.
		[[nodiscard]] static bool self_test_splash_damage_share();
		// The speed composition, unreachable in play past Chill's single 0.667: an increase, an increase against
		// a reduction, two reductions compounding. Its third shape, pinned as the record of what was decided.
		[[nodiscard]] static bool self_test_speed_composition();
		// The one-tile tolerance (spells.md 4.56), bounded client trust: the four decisions and the range re-check,
		// since an off-by-one only reads as spells feeling sticky or slippery. Pure.
		[[nodiscard]] static bool self_test_aim_tolerance();
		// HB-0853: the seeded regen numbers, the Spirit interpolation at 10 / mid / cap, the average share, the variety
		// bounds, the recovery multiplier and the fractional carry. Pure.
		[[nodiscard]] static bool self_test_regen_share_model();
		// HB-0852/HB-0853 on a world: the fixed wait, the HP countdown freezing in combat and resuming where it stopped
		// with MP and SP unaffected, which damage paths count (and a heal does not), and a small pool's carry and cap.
		[[nodiscard]] static bool self_test_regen_combat_pause(hb::shared::db::database& world, map_service& maps);
		// Ground fields (ground_fields.md): placement gates, the 64-cell clamp, the perpendicular wall, stacking
		// (6a/6b/6c), the empty beat schedule, and a tick striking its own caster in safe mode (2026-09-07).
		[[nodiscard]] static bool self_test_ground_field_rules();

		// A periodic status tick announces its damage (silent until 2026-09-07). Pins the message's shape,
		// including the deliberate 0/none cast_id, spell_id and element. Pure.
		[[nodiscard]] static bool self_test_status_tick_readout();
		// The roll and the tooltip are one formula (spells.md 4.74): every roll of a band against the client's band
		// from the cache row through the real codec, plus Great Heal's and Heal's figures from legacy world 0113.
		[[nodiscard]] static bool self_test_outcome_magnitude_scaling();
		// The chain of command (spells.md 4.74): a field's status names the field's caster, and its tick's spell_hit
		// names that caster; the status also records the field, the placing cast and the spell.
		[[nodiscard]] static bool self_test_status_chain_of_command();
		// The status sweep's two rules (spells.md 4.74): a chasing, mid-step creature keeps taking ticks, and a
		// tick at the damage floor pays 0 and announces nothing; burn, with no floor, pays in full and can kill.
		[[nodiscard]] static bool self_test_status_tick_sweep_rules();
		// A harmful status is an attack (spells.md 4.77), on real sessions: a harmful status opens the victim's
		// window as a blow does; beneficial, self, no-change and sessionless authors open nothing; the field path too.
		[[nodiscard]] static bool self_test_status_application_aggression();
		// A ticking status's strength rides the wire (spells.md 4.78): the interval round-trips, build_status_effects
		// fills magnitude and tick_ms, and the message round-trips at nineteen bytes an entry.
		[[nodiscard]] static bool self_test_status_effects_wire();
		// Death sheds every status not flagged to persist (spells.md 4.79), on a player and a creature, each death
		// path by name; the broadcast set is exactly the survivors, a corpse refuses their ticks.
		[[nodiscard]] static bool self_test_death_sheds_statuses();
		// A status that authors a magnitude never lands below 1 (spells.md 4.78), including a sliver landing on a
		// live Poison; a row authoring no magnitude still lands at 0.
		[[nodiscard]] static bool self_test_status_magnitude_floor();
		// A re-cast keeps the strongest and the longest (spells.md 4.81), through reapply_active_status: magnitude
		// and expiry independently, source and interval follow the kept magnitude, no due tick postponed.
		[[nodiscard]] static bool self_test_status_reapply_strongest();

		// The four action gates' composition (spells.md 4.50 items 15, 16, 19): an OR per gate, independent of the
		// others and of the speed factor. The only way to reach a two-status case at all.
		[[nodiscard]] static bool self_test_status_gate_composition();
		// Breaks-on-damage (legacy world 0096) reads a health delta three ways: harm breaks, a heal and a zero delta do
		// not; and the same blow that breaks Hold Person leaves Paralyze standing.
		[[nodiscard]] static bool self_test_damage_break_rule();
		// The two action-break columns (legacy world 0104) as the whole 3x3 grid of cause against column, plus the
		// default row (breaks on nothing) and cast independent of attack.
		[[nodiscard]] static bool self_test_action_break_rules();
		// An indefinite status (user, 2026-09-08): the 0.0 sentinel never expires, a timed one still does, and
		// expiry_outlasts orders the sentinel both ways.
		[[nodiscard]] static bool self_test_indefinite_status_lifetime();
		// Where a conjured body goes (user, 2026-09-08): never the origin tile, the boxed-in case, and nearest first.
		[[nodiscard]] static bool self_test_summon_placement_search();
		// Two players never share a tile (user, 2026-09-15; resolve_landing_tile): free tile as asked, the nearest
		// free one, or refused; pinned against a whole packed row, the measured shape of the bug.
		[[nodiscard]] static bool self_test_landing_tile_search();
		// The pre-entry deadline (2026-09-15): not due at accept or exactly at it, due just past it, never due once
		// a world_enter_request is received; other traffic does not push it out.
		[[nodiscard]] static bool self_test_pre_entry_timeout();
		// HB-0151: the grace stands from arrival to its deadline, never on a corpse or with none set, and only
		// real input ends it.
		[[nodiscard]] static bool self_test_arrival_grace();
		// Berserk's output factor (spells.md 4.50 item 18): 1.0 is the identity, boons compound as a product, and
		// there is no floor. The shipped-row block reads hb_world and SKIPS, warned, when the seed is absent.
		[[nodiscard]] static bool self_test_damage_output_composition(const spell_service& spells);
		// The 4.73b acceptance identity over the shipped catalog (legacy world 0112): no player-visible damage number
		// moved, each half pinned by name over every spell. SKIPS, logged, without all four statuses.
		[[nodiscard]] static bool self_test_damage_type_model(const spell_service& spells);
		// The no-damage-zone truth table (spells.md 4.57), whose row that matters is offensive + zone forbids +
		// flagged castable = ALLOWED; a no-damage zone is a tile with a map_tile_flags no_damage row (HB-0757).
		[[nodiscard]] static bool self_test_no_damage_zone_gate();
		// Where a status rider stops on the protection curve (the poison-cloud bug, user 2026-09-08): stacking never
		// reaches immunity, and a remainder of exactly zero stops a rider. Drives the real fold and predicate.
		[[nodiscard]] static bool self_test_status_immunity_gate();
		// The resurrection eligibility rule (spells.md 4.50 item 8), every answer invisible in play from either side.
		[[nodiscard]] static bool self_test_resurrect_eligibility();
		// The death action lock (2026-09-09): only entity::advance() reopens it, so the same death/revive cycle is
		// run with the clock ticked and without, pinning the fix as the CLOCK. Pure, no world.
		[[nodiscard]] static bool self_test_death_action_lock();
		// The cast gate's stat backstop and its order (2026-09-09): Resurrection (INT 100 / SPI 200) cast by INT 200
		// / SPI 10 must say spirit_too_low. The wire carries one code, so the order is the message.
		[[nodiscard]] static bool self_test_stat_gate_notice();
		// HB-0388 over a hand-built catalog: worn mana save sums and caps, none from the bag or a broken piece, the
		// 1999 rounding, the damage bonus as a product, and both gates' cells (hands, item, and neither asked).
		[[nodiscard]] static bool self_test_cast_gear();
		// HB-0388 on the world: the shipped gated spell refused at arm, release and resolve without its item (nothing
		// armed or spent, item_required said) and paid less its mana save with it; the hand rule refusing a held
		// weapon before any cost; the damage bonus on a landed hit; a potion used through its effect slot.
		[[nodiscard]] static bool self_test_gear_casts(hb::shared::db::database& world, map_service& maps);
		// HB-0466: rings on either finger, the full-body suit and its reverse, and cure_poison.
		[[nodiscard]] static bool self_test_item_slot_codes(hb::shared::db::database& world, map_service& maps);
		// HB-0411 on the world, with a synthetic destination spell: a free tile is landed on EXACTLY (and observers are
		// told); the caster's own tile, a living body, a wall and an out-of-range aim refuse the click and hold the arm;
		// a tile taken during the wind-up un-releases the cast; the mana is paid only by the landing cast; a corpse does
		// not hold a tile; and perform_warp's exact landing aborts where the default one slides.
		[[nodiscard]] static bool self_test_teleport_casts(hb::shared::db::database& world, map_service& maps);
		// --- HB-0395 groundwork: one fire point per future hook ---

		// The health funnels hand back what they applied and each caller shows that: a spell, an arrow and a field
		// tick on a player under arrival grace show 0, an ungraced hit shows the hp it took, a status tick the same;
		// each caller names its delivery.
		[[nodiscard]] static bool self_test_health_funnel_outcome(hb::shared::db::database& world, map_service& maps);
		// One outgoing damage point: a fixed creature roll lands the same on a player and on a creature.
		[[nodiscard]] static bool self_test_creature_damage_point(hb::shared::db::database& world, map_service& maps);
		// One reach decision: a chasing creature strikes a player and a creature in reach and neither past it.
		[[nodiscard]] static bool self_test_attack_gate_reach(hb::shared::db::database& world, map_service& maps);
		// A mid-chase switch keeps the point of contact and the give-up clock; take_target re-anchors.
		[[nodiscard]] static bool self_test_target_switch_keeps_leash();
		// Every status removal - expiry, a damage break, death, a spell's and a field's dispel - passes end_statuses
		// under its reason, and a status landing names its carrier.
		[[nodiscard]] static bool self_test_status_end_funnel(hb::shared::db::database& world, map_service& maps);
		// A player's cast costs what the arm worked out, even when the worn gear changes before the resolve.
		[[nodiscard]] static bool self_test_arm_time_spell_cost(hb::shared::db::database& world, map_service& maps);
		// A creature's cast: its own mana, the base magnitude, a faction cast sparing its own side and a keeper, an
		// everyone cast sparing only the keeper, and an unaffordable cast refused with nothing spent.
		[[nodiscard]] static bool self_test_creature_cast_target_rule(hb::shared::db::database& world,
		                                                             map_service& maps);
		// A creature killed while its cast is still landing: the cast is not abandoned and its blast lands.
		[[nodiscard]] static bool self_test_creature_cast_outlives_caster(hb::shared::db::database& world,
		                                                                 map_service& maps);
		// No release fizzles at any INT while magic failure is unbuilt (HB-0261): the chance is 100 at INT 12, 26 and 50.
		[[nodiscard]] static bool self_test_spell_success_chance();
		// HB-0375: the bow's falloff curve at the default dials (0, 1, 7.5, 15 tiles -> 100, 99, 82, 50%) and its
		// clamp, the range gate with its reach circle, the rounding rule, the impact delay and the attack_event /
		// ranged_impact / item row wire. Pure, no world.
		[[nodiscard]] static bool self_test_ranged_falloff_and_reach();
		// HB-0375: shots on the self-test's world with the seeded Long Bow and Arrow - one arrow spent from the first
		// matching stack at the click, the bow worn, the damage landing at the delay and not before; a dash fired as
		// basic, a target past max range not shot at, a critical at long range, the no-ammo outcome, the Ctrl gate on
		// a non-hostile target, a peace attack as a melee swing (1 tile) or refused (5 tiles), and an arrow wasted on
		// a target that died in flight. FAILS when hb_world lacks long_bow or arrow.
		[[nodiscard]] static bool self_test_ranged_shot(hb::shared::db::database& world, map_service& maps);
		// HB-0463/0464/0465: faction-locked equip, pickup and shop buy refused (and allowed for the faction); ammo
		// matched by sub-type, the lowest-row id stack first; the seeded hero sets, a full set stamping the
		// flameburst on an attack_event, three pieces plus the cape not.
		[[nodiscard]] static bool self_test_item_faction_ammo_sets(hb::shared::db::database& world, map_service& maps);
		// HB-0378 (user, 2026-10-06): the attack_modes bits on both requests, may_strike's whole table, every gate
		// cell for a swing on the self-test's world, and the seeded Blizzard sparing its caster with safe mode on and
		// striking them with it off. FAILS when hb_world lacks blizzard.
		[[nodiscard]] static bool self_test_attack_modes(hb::shared::db::database& world, map_service& maps);
		// HB-0375/HB-0376 (user, 2026-10-06): one Buy is at most one stack and one stack per item id - 1500 arrows
		// clamp to 1000, 990 held buy 10, 1000 held are refused with inventory_full, 5 Long Bows buy 1; 45 potions
		// held buy 5; a buy-back takes the stack's room and the pool keeps the rest; a pickup of 800 beside 500
		// takes 500. FAILS when hb_world lacks the 0014/0015 bow, arrow, the potion or their shop rows.
		[[nodiscard]] static bool self_test_shop_purchase_quantity(hb::shared::db::database& world, map_service& maps);
		// HB-0516: the city tax at 3% - 1000 and 50 rounded down both ways; a sale pays the after-tax value and a
		// buy or buy-back pays the list price, each crediting the town; repair prices from the after-tax value; a
		// shop with no town credits nothing.
		[[nodiscard]] static bool self_test_city_tax(hb::shared::db::database& world, map_service& maps);
		// HB-0521: buy_rate scaling, an unsellable item that still repairs, and a listing with no cost row dropped.
		[[nodiscard]] static bool self_test_sale_rules(hb::shared::db::database& world, map_service& maps);
		// HB-0527: a faction shop refuses travelers and the other faction, opens for its own and for GM mode, and GM
		// mode lists and buys a faction-restricted ware.
		[[nodiscard]] static bool self_test_faction_shops(hb::shared::db::database& world, map_service& maps);
		// HB-0516 carry: 3% of 15 credited 100 times is 45 gold, a 1000 x 1g trade is 30, and a remainder survives a
		// reload of the stored row.
		[[nodiscard]] static bool self_test_city_tax_carry(hb::shared::db::database& world, map_service& maps);
		// HB-0506: the cost wire and its cap, gold counting the gold item only, a currency shortfall changing
		// nothing, a mixed gold + token buy across stacks taxed on the gold part, and a buy-only vendor.
		[[nodiscard]] static bool self_test_currency_prices(hb::shared::db::database& world, map_service& maps);
		// The magic shop's learn gate and its order (magic-shop.md sect. 8): each refusal in turn, stats before gold
		// (INT 90, 10,000 gold asking for Armor Break hears int_too_low), and the spell_learn_result wire values.
		[[nodiscard]] static bool self_test_spell_learn_gate();
		// The magic shop's three messages byte for byte: sizes, a -1 price round trip, the max_spell_shop_rows
		// cap, a truncated learn request refused, and the frozen ids and offering kind.
		[[nodiscard]] static bool self_test_spell_shop_wire();
		// Confuse Language's scrambler (spells.md 4.50 item 22): same length, spaces kept, lowercase ASCII, and
		// actually different from the input - the one assertion that says the spell works.
		[[nodiscard]] static bool self_test_chat_jumble();
		// Safe attack mode's self-skip over every outcome kind (the Cancellation bug): a per-KIND rule, and an
		// unclassified kind fails as "not harm", the direction that fails visibly.
		[[nodiscard]] static bool self_test_self_harm_rule();
		// The summon's heel (user, 2026-09-08): the heel distance, the trimmed path, the orphan answer, the one
		// leash test a chase-drop and an acquisition share, and the leash pull's pure rules (HB-0272).
		[[nodiscard]] static bool self_test_summon_follow_rule();
		// Target inheritance's truth table: the three refusals (own summoner, a littermate, the retarget floor) and
		// the defensive row, which must answer differently with the dial off and identically with it on.
		[[nodiscard]] static bool self_test_summon_target_inheritance();
		// Why a chase ends (spells.md 4.67): the six verdicts and their precedence, so a GONE target is never
		// logged as lost to concealment, and the give-up clock's pure rules (HB-0278). Only the decision is driven;
		// the follow-up needs a world.
		[[nodiscard]] static bool self_test_chase_drop_reasons();
		// The delete guard's messages (2026-09-16): sizes, round trips, truncation refused, the frozen ids 0x0103 /
		// 0x0104 in the inter-server block, and presence_verdict, where an entered session wins.
		[[nodiscard]] static bool self_test_character_presence();
		// The link's hb_schema check (P4): sizes, round trips, truncation refused, ids 0x0105 / 0x0106 in the
		// block, and both directions' verdicts - a mismatch, a malformed hash and an accept with a wrong echo.
		[[nodiscard]] static bool self_test_interserver_hello();
		// HB-0573: the build gate's admission matrix, the seven requests' token round trips and the new result numbers.
		[[nodiscard]] static bool self_test_build_gate();
		// cache_update_batch (HB-0477): its id, the count + verbatim cache_update bodies, a round trip, a short payload.
		[[nodiscard]] static bool self_test_cache_update_batch();
		// HB-0555: a ~75 KB cache_sync answer splits into parts under the cap, every resource kept once.
		[[nodiscard]] static bool self_test_cache_sync_split();
		// HB-0796: cache_ledger_request / cache_ledger ids, byte layout, round trip, and every refusal.
		[[nodiscard]] static bool self_test_cache_ledger_wire();
#ifdef DEF_CLAUDE_TESTING
		// HB-0478: the wire, the shared parser's order, the per-role blob, resolve (a gated command answers byte for
		// byte as a missing one), the link step and the audit statement.
		[[nodiscard]] static bool self_test_chat_commands();
		// HB-0479: the GM wire bytes, the world-enter self notice, /gm --on/--off/toggle/bad_value with its observer
		// broadcast, GM world chat to everyone, a non-GM traveler still refused, and the probe's audit detail.
		[[nodiscard]] static bool self_test_gm_mode(hb::shared::db::database& world, map_service& maps);
		// HB-0587: /spawn by id and by name, plain and modified, never persisted; an unknown creature, an amount
		// outside 1..max_amount and a bad flag each refused.
		[[nodiscard]] static bool self_test_spawn_command(hb::shared::db::database& world, map_service& maps);
		// HB-0593: the chat_value packets, /createitem (bag limit, force), /removeitem (over-ask), the dropdown query's
		// gate and the audit direction.
		[[nodiscard]] static bool self_test_item_commands(hb::shared::db::database& world, map_service& maps);
		// HB-0882: /kill (nearest, --radius, bad radius, nothing in reach, invulnerable spared, GM credited).
		[[nodiscard]] static bool self_test_kill_command(hb::shared::db::database& world, map_service& maps);
		// HB-0536: bag rows past the ceiling mailed newest first, split by the attachment limit, uiids kept, one atomic
		// unit a letter, a refused letter returning its rows.
		[[nodiscard]] static bool self_test_bag_overflow(hb::shared::db::database& world, map_service& maps);
		// HB-0840: Agile's haste and floor, Poisonous (chance, tick band, G.5's no-reapply, shake and no expiry), copy
		// prices, drop / pickup and sell / buy-back keeping the roll, and every new wire field.
		[[nodiscard]] static bool self_test_affix_paths(hb::shared::db::database& world, map_service& maps);
		// HB-0597: dyes - the use_item_on_item_request wire, a dyed bag and worn item (unit + broadcast), the refusals
		// spending nothing, a plain use ignored, Clear back to 0 and the colour read back by the character load.
		[[nodiscard]] static bool self_test_dyes(hb::shared::db::database& world, map_service& maps);
		// HB-0630: a hit casts the weapon's spell; no target, a kill or a peace swing does not; Magic and exp are earned.
		[[nodiscard]] static bool self_test_cast_on_attack(hb::shared::db::database& world, map_service& maps);
		// HB-0770: the combat profile from worn gear, a blocked, a from-behind and a dodged blow, the creature block
		// hook and the coalesced combat_stats send.
		[[nodiscard]] static bool self_test_combat_stats(hb::shared::db::database& world, map_service& maps);
		// HB-0638: an invulnerable creature refuses a forced swing, a staff bolt, a single-target and an area spell,
		// a harmful status and creature prey, with no hit, number or aggro.
		[[nodiscard]] static bool self_test_invulnerable_target(hb::shared::db::database& world, map_service& maps);
		// HB-0724: god mode - every damage path lands 0 and no death; afflictions still land; no prey, retaliation,
		// summon defence or strike; on drops a chase; off restores; the bot bit needs bit 0.
		[[nodiscard]] static bool self_test_god_mode(hb::shared::db::database& world, map_service& maps);
		// HB-0856..0863: the special items' wire (0x0248's 10 bytes, the 26-byte effect row, glow, worn_glow, the
		// creatures blob's category section).
		[[nodiscard]] static bool self_test_special_items_wire();
		// HB-0856..0863: the ability state machine, the one-ability rule, the ability hits, the Blood cut, the day /
		// night, category and reach bonuses, row 226 and the boot faults (special_items_contracts.md WP-server).
		[[nodiscard]] static bool self_test_special_items(hb::shared::db::database& world, map_service& maps);
		// HB-0843: uniqueness groups through the handlers - equip (a group of two, GM mode obeys), pickup, GM grant with
		// --force, the entry shed, the letter home with its loc reference and notice 92, the refused take, the refused
		// letter unit returning the row.
		[[nodiscard]] static bool self_test_unique_groups_paths(hb::shared::db::database& world, map_service& maps);
		// HB-0846 / HB-0850: Mana Converting and the HP / MP / SP recovery kinds - the profile sums, the converting
		// funnel with its live cap, and the recovery percent the regen tick reads.
		[[nodiscard]] static bool self_test_mana_recovery(hb::shared::db::database& world, map_service& maps);
		// HB-0488 / HB-0776: per-element absorb under the shared cap, and stat bonuses past the per-stat cap.
		[[nodiscard]] static bool self_test_stat_absorb(hb::shared::db::database& world, map_service& maps);
		// HB-0873: weapon damage as 1999 dice (the shape, the bell-shaped roll) and the melee STR multiplier.
		[[nodiscard]] static bool self_test_damage_dice();
		// HB-0875: the drop spiral's shape, a blocked tile skipped, the gold range, no drops for drops_nothing / a
		// summon / no player killer, the cursor advancing only on a drop, a full tile skipped and a seeded 9-pass layout.
		[[nodiscard]] static bool self_test_creature_drops(hb::shared::db::database& world, map_service& maps);
		// HB-0883: the impact_line roll's band (3 wide straight, 2 angled, diagonals included), the zone's 2x2 and its
		// 4 picks with repeats, the beats, the hit cap with splash outside it, the caster's safe aim and m_roll untouched.
		[[nodiscard]] static bool self_test_impact_line(hb::shared::db::database& world, map_service& maps);
		// God's Hand: the ray_band footprint (direct steps, splash sides, once per tile, stops before the zone, never
		// the caster), the ray_impact zone as one beat with a full centre and splash ring, and the 1/1 hit caps.
		[[nodiscard]] static bool self_test_ray(hb::shared::db::database& world, map_service& maps);
		// HB-0767: where a revive lands (Hall of Rebirth, enemy-city jail, traveler start map) and the 3-minute jail
		// lock (pad and Recall refused, expiry, the release countdown and home-town warp, the off-map return check, and
		// place_entry for a jail map with and without a live sentence). save_player's row is not covered.
		[[nodiscard]] static bool self_test_revive_jail(hb::shared::db::database& world, map_service& maps);
		// HB-0753: the debug_teleport_query / debug_teleport_table wire round trips and the reply for a session.
		[[nodiscard]] static bool self_test_debug_teleport_table(hb::shared::db::database& world, map_service& maps);
		// HB-0751: holiday_changed reaches entered sessions alone and only on a change; every /holiday branch.
		[[nodiscard]] static bool self_test_holidays(hb::shared::db::database& world, map_service& maps);
		// HB-0794: the player statistics - taps, session close, replayed close, crash close, the kept-sessions cap, play
		// time, the boot sweep and the file round trip, on files under .claude/scratch/server; then the 0x023B / 0x023C
		// wire, the owner's view (file + handed over + unflushed) and the Statistics tab's push rules.
		[[nodiscard]] static bool self_test_player_statistics(hb::shared::db::database& world, map_service& maps);
		// HB-0732: the spell_forgotten wire; the bot grant (role, resolve, blob, its re-send) and its target guard;
		// /setlevel caps and resets, /setstats bounds and budget, /learnspell gates, force and all, /forgetspell.
		[[nodiscard]] static bool self_test_gm_character_commands(hb::shared::db::database& world, map_service& maps);
		// HB-0629: the path wire (request, result, world_enter tail, archetypes blob) round trips and ids.
		[[nodiscard]] static bool self_test_path_choice_wire();
		// HB-0629: the creation set at a first entry, every choice refusal, the free low-INT spell grant, the bag-only
		// rule, a second confirm, and a refused unit given back.
		[[nodiscard]] static bool self_test_paths(hb::shared::db::database& world, map_service& maps);
		// HB-0562: the five whisper messages, delivery with its echo (the dead may whisper), to_self, an invalid
		// name, the text gates, channel 2 refused on chat, presence and its bucket, and the chat log queue.
		[[nodiscard]] static bool self_test_whispers(hb::shared::db::database& world, map_service& maps);
		// HB-0844: the link token, the two lookup messages, a forged link stripped, the delivery record and its bound,
		// the scope refusal, the rate limit, a frozen, offline and gone copy.
		[[nodiscard]] static bool self_test_chat_links(hb::shared::db::database& world, map_service& maps);
		// HB-0563: the six social messages, the add refusals (self, caps, faction, traveler), remove, the visibility
		// settings per field, the presence push, and ignore filtering of say, faction, whisper and presence.
		[[nodiscard]] static bool self_test_social(hb::shared::db::database& world, map_service& maps);
		// HB-0624: the friend and ignore lists load in order, two reads a list.
		[[nodiscard]] static bool self_test_social_load();
		// HB-0605: the nine mail messages, the gate, every send refusal, the atomic send (letter, postage, items, tax),
		// a refused send put back, open, take (gold and item, bag full), delete and its return, expiry and keep, GM and
		// system mail, the 30 and the 100, the inbox load and its arrivals, and the buckets.
		[[nodiscard]] static bool self_test_mail(hb::shared::db::database& world, map_service& maps);
		// HB-0896: the seven warehouse messages, notices 85..89, the stage table's rules and the move causes.
		[[nodiscard]] static bool self_test_warehouse_wire();
		// HB-0896: storage rows kept out of the bag at entry, the account's storage read, open, store (whole, part,
		// merge, full), a refused store put back, expand (charged, stale), take (whole, stack, bag full), the Shared
		// tab across two characters of one account, rows held while a unit is in flight (own and Shared), the ledger
		// through it all, a deleted character's tab forgotten, and the leave.
		[[nodiscard]] static bool self_test_warehouse(hb::shared::db::database& world, map_service& maps);
		// HB-0897: tabs over capacity at an open mail exactly their newest rows (Character and Shared) and the oldest
		// stay; the letter split (five rows, gold one of them, one purse a letter); storage and letter balances equal
		// their rows; a refused letter puts its rows back.
		[[nodiscard]] static bool self_test_warehouse_overflow(hb::shared::db::database& world, map_service& maps);
		// HB-0885: an id kept through drop / pickup and sale / buy-back, provenance on a mint, the hand-off's
		// compare-and-swap, a dupe quarantined with both holders flagged, a one-copy refusal repaired, a deleted
		// holder, equipment kept and the rest deleted on destruction, the entry check.
		[[nodiscard]] static bool self_test_provenance(hb::shared::db::database& world, map_service& maps);
		// HB-0845: refused GM grants (a top-up, whole rows, under a later landed unit), gold, a removal, level gold and a
		// craft and a spell learn leave memory equal to the database; a withdrawal for a character not online writes
		// nothing.
		[[nodiscard]] static bool self_test_refusals(hb::shared::db::database& world, map_service& maps);
		// HB-0898: the stack rule, the uiid sequence, the sweep, S6's fold, the wire's uiid fields
		[[nodiscard]] static bool self_test_item_uiid(hb::shared::db::database& world, map_service& maps);
		// HB-0887: drop and pickup postings, the settle in grace and enforce mode, the overdraft refusal, a refused
		// unit's postings taken back, and the world-entry opening against S6.
		[[nodiscard]] static bool self_test_ledger(hb::shared::db::database& world, map_service& maps);
		// HB-0889: the audit's fold and reads, drift and its adjustment, a read overlapping a refusal, the orphan sweep,
		// the id seeding and the cadence.
		[[nodiscard]] static bool self_test_ledger_audit(hb::shared::db::database& world, map_service& maps);
		// HB-0892 / HB-0893: two whole boots over a scripted store - a type joining (max_stack 1 -> 20) opens every
		// offline holder, then turning whole again (20 -> 1) records and splits its rows within each holder's room.
		[[nodiscard]] static bool self_test_ledger_boot(hb::shared::db::database& world, map_service& maps);
		// HB-0603: a dyed copy keeps its colour through drop + pickup and sell + buy-back (self_test_dyes calls it).
		[[nodiscard]] static bool self_test_dye_round_trips(world_runtime& sim, client_session& dyer,
		                                                    hb::shared::db::database& world, std::uint64_t dyed_row_id,
		                                                    int dyed_item_id, int dye_colour);
		// HB-0515: the traveler cap, the hall town, each refusal notice and the grant.
		[[nodiscard]] static bool self_test_citizenship(hb::shared::db::database& world, map_service& maps);
		// HB-0519: both switch directions, a traveler, the wrong town, the cooldown, the criminal, the reach, and the
		// enemy-faction attack gate opening and closing with it.
		[[nodiscard]] static bool self_test_engagement_switch(hb::shared::db::database& world, map_service& maps);
		// HB-0524: a cast_on_self scroll recalls its reader and is spent; a refused cast keeps the scroll.
		[[nodiscard]] static bool self_test_recall_scroll(hb::shared::db::database& world, map_service& maps);
#endif
		// The whole-second ground windows (2026-09-16): dropped_at floors, both deadlines ceil, an exact second
		// stays put, an unowned item has no protect deadline, and the load-time clamp.
		[[nodiscard]] static bool self_test_ground_item_windows();
		// Write-behind player units (db_off_tick P3): id sequences, a shop buy as one atomic unit (dropped whole,
		// replayed once), the barrier verdict and order, and a creature dirty on hp alone.
		[[nodiscard]] static bool self_test_player_write_units();
		// The async preload (db_off_tick P4): a read sees only the writes queued before it, a foreign or failed read
		// keeps nothing, and the reservation carries the whole character to the claim.
		[[nodiscard]] static bool self_test_async_preload();
		// HB-0248: wake, stay awake after the player leaves, settle, the grace, sleep; a status and a summon stay
		// awake; a summon follows its owner's map.
		[[nodiscard]] static bool self_test_creature_activity();
		// HB-0258: a creature's rest between strikes is its delay less up to the variance, floored, status-scaled.
		[[nodiscard]] static bool self_test_creature_swing_rest();
		[[nodiscard]] static bool self_test_creature_regen(hb::shared::db::database& world, map_service& maps);
		// HB-0249: the one save gate, the map cycle's order and skip, a step's cost, the writer's cap and shutdown.
		[[nodiscard]] static bool self_test_creature_save_cycle();
		// HB-0253, pure: a live creature takes a changed template and keeps its HP clamped; a held item takes a
		// changed maximum durability.
		[[nodiscard]] static bool self_test_content_refresh();
		// HB-0253, against the self-test's own hb_verify_ world schema (skipped on any other): a changed item,
		// spell, creature and shop row reaches its catalog before anything is pushed; a refused reload swaps and
		// pushes nothing; an unchanged check swaps nothing. HB-0330/0334: a footprint and a use range edit reach
		// the maps' catalog, and a refused footprint keeps the old one.
		[[nodiscard]] static bool self_test_content_reload(hb::shared::db::database& world, map_service& maps);
		// HB-0582: the DEV test spawns file - bad entries skipped, ids, the wander override, never stored, the
		// fingerprint that makes /reload re-read it, and a broken file that never fails the load.
		[[nodiscard]] static bool self_test_test_spawns(hb::shared::db::database& world, map_service& maps);
		// HB-0133: each shop sell refusal is told to the player - a stale shop closed, a missing item and an
		// unsellable one answered with their notice - and nothing is sold.
		[[nodiscard]] static bool self_test_shop_sell_refusals(hb::shared::db::database& world, map_service& maps);
		// HB-0279: a rectangle whose random rolls all miss still yields its one usable tile, and a rectangle,
		// anchor and rings with none yield nothing.
		[[nodiscard]] static bool self_test_spawn_tile_pick(hb::shared::db::database& world, map_service& maps);
		// HB-0390: respawn on a player's map, none on an empty one, the boot window, and the fresh-spawn window.
		[[nodiscard]] static bool self_test_map_respawn(hb::shared::db::database& world, map_service& maps);
		// HB-0391: map-bound random spawns - weights, town singles, followers, the cap, the distance rule, the
		// HB-0390 gates, and that none is ever stored.
		[[nodiscard]] static bool self_test_random_spawns(hb::shared::db::database& world, map_service& maps);
		// HB-0393: a random spawn's chase_distance tethers its target to it; a fixed spawn's leash is unchanged.
		[[nodiscard]] static bool self_test_random_tether(hb::shared::db::database& world, map_service& maps);
		// HB-0394: the 1999 cadence - jitter and tick rounding, one action per beat, troll and wyvern beats against
		// 1999's projected means, and the walk_ms default path.
		[[nodiscard]] static bool self_test_creature_cadence(hb::shared::db::database& world, map_service& maps);
		// HB-0329 / HB-0900: a preload for any character of an account in the world answers already_in_game naming it;
		// a forced entry marks the account's session and holds its preload until the session is gone.
		[[nodiscard]] static bool self_test_preload_duplicate(hb::shared::db::database& world, map_service& maps);
		[[nodiscard]] static bool self_test_entry_recall(hb::shared::db::database& world, map_service& maps);
		// HB-0483 end to end through a scripted store: the recall's row rewrite, the next login, the untouched cases.
		[[nodiscard]] static bool self_test_entry_recall_round_trip(hb::shared::db::database& world, map_service& maps);
		// HB-0354: the post-action move hold through the real handlers - a step inside it is refused as
		// action_recovery, one from hold - tolerance is accepted, a cancel starts it (an empty one does not), a held
		// attack is not slowed, and the stagger refusal is unchanged.
		[[nodiscard]] static bool self_test_post_action_move_hold(hb::shared::db::database& world, map_service& maps);
		// HB-0265, pure: the sight floor lifts an aggressive creature's aggro radius and no other's, at spawn and
		// on a content reload.
		[[nodiscard]] static bool self_test_creature_sight_floor();
		// HB-0266, pure: when a chase plans again - a new target, a target that moved, a path that ran out
		// elsewhere, a thrown-away plan - and when it keeps the path it has.
		[[nodiscard]] static bool self_test_chase_replan_rule();
		// HB-0266, on real maps: a search on the reused scratch returns the path, the node count and the budget
		// verdict of the plain search, pair for pair, and a map's regions say "unreachable" exactly when a full
		// search fails to arrive.
		[[nodiscard]] static bool self_test_path_search_identity(const map_service& maps);
		// HB-0265 / HB-0272, on a runtime built over the self-test's world: a wanderer mid-path acquires; the leash
		// is measured from the point of contact; a leash pull ignores targets until back in the wander range; a
		// posted creature walks back to its post; a pulled creature evades a striker outside its spawn leash.
		[[nodiscard]] static bool self_test_creature_targeting(hb::shared::db::database& world, map_service& maps);
		// HB-0272: the slow-kiter measurement (one `leash pull kiter` line), and a summon still leashed to its owner.
		[[nodiscard]] static bool self_test_leash_pull(hb::shared::db::database& world, map_service& maps);
		// HB-0273, measured: a creature struck from range by a caster who stands still, outside and inside its
		// spawn leash. Read its `leash reach` lines.
		[[nodiscard]] static bool self_test_leash_reach(hb::shared::db::database& world, map_service& maps);
		// HB-0278: a creature the terrain offers no path gives its target up after
		// combat.creature_chase_give_up_seconds and does not take it again for
		// combat.creature_give_up_ignore_seconds - or, pulled from outside its wander range, until it is home; in
		// reach, rooted or kept away by bodies alone it does not give up; a pet leashed to its owner is not asked.
		// Measured: its `chase give-up` lines.
		[[nodiscard]] static bool self_test_chase_give_up(hb::shared::db::database& world, map_service& maps);
		// HB-0268: a saved creature is rolled onto a fresh tile of its spawner's area at boot - the whole seeded
		// world, measured (its `boot placement` line) - with a post, a full area and the stale row's save step.
		[[nodiscard]] static bool self_test_boot_placement(hb::shared::db::database& world, map_service& maps);
		// HB-0267: acquisition takes the nearest candidate that passes every filter, players and creatures
		// together, with the tie rules kept.
		[[nodiscard]] static bool self_test_acquisition_filters(hb::shared::db::database& world, map_service& maps);
		// HB-0274: a posted creature whose post is held stands beside it, which counts as back, and tries the
		// post again every combat.creature_post_retry_seconds - searching for no path in between.
		[[nodiscard]] static bool self_test_posted_creature(hb::shared::db::database& world, map_service& maps);
		// HB-0262: a reloaded config is one swap, and each new key changes what the runtime then does.
		[[nodiscard]] static bool self_test_config_apply(hb::shared::db::database& world, map_service& maps);
		// HB-0311: a swap that moves the rules, the pools, hunger, the curve, the day or the shop rates updates what
		// live sessions hold and only then pushes; world entry sends world_rules right behind the response.
		[[nodiscard]] static bool self_test_config_push(hb::shared::db::database& world, map_service& maps);
		// The messages queued on a session's connection from byte `from` on (a self-test runs no flush).
		[[nodiscard]] static std::vector<hb::shared::net::message> self_test_queued_messages(
			const client_session& session, std::size_t from);
		// HB-0637: every swing resolution queued on a session's connection from byte `from` on, in order; closes the
		// open batch first so its entries are counted.
		[[nodiscard]] static std::vector<hb::shared::net::swing_resolution> self_test_swing_resolutions(
			client_session& session, std::size_t from);
		// --- HB-0775: item requirements and the full swing (world_runtime_self_test_item_requirements.cpp) ---
		// The shared rule: the melee minimum, hard requirements, full stats with gear, the swing and wind-up, the wire.
		[[nodiscard]] static bool self_test_requirement_rules();
		// The runtime: equip refusals with their notice, the swing at half STR, auto-unequip to the bag and to the
		// feet with the bag full, and the AGI bow bonus.
		[[nodiscard]] static bool self_test_item_requirements(hb::shared::db::database& world, map_service& maps);
		// --- HB-0637: pending melee swings (world_runtime_self_test_swings.cpp) ---
		// The swing_resolutions wire: round trip, the layout, every refusal.
		[[nodiscard]] static bool self_test_swing_resolution_wire();
		// The lifecycle: impact timing, landing, cancel by flinch and death, DoT never flinching, the re-checks at
		// impact, criticals, peace, creature swings, and the kill's ordering.
		[[nodiscard]] static bool self_test_pending_swings(hb::shared::db::database& world, map_service& maps);
		// A creature's gate swing as the observer saw it, landed: the attacker's pending swing lands at `now`, and the
		// last attack_event since `from` takes its resolution's hit, damage and killed. nullopt with no attack_event.
		[[nodiscard]] static std::optional<hb::shared::net::attack_event> self_test_landed_gate_swing(
			world_runtime& sim, client_session& observer, std::uint32_t attacker_id, double now, std::size_t from);
		// --- HB-0399: the motion bundle (world_runtime_self_test_motion.cpp) ---
		// The wire: round trip, every strict refusal, and the byte layout.
		[[nodiscard]] static bool self_test_motion_bundle_wire();
		// The connection's batch: the cap closes into the same stream, another message closes it first, an
		// overtaking message does not, and a send closes it.
		[[nodiscard]] static bool self_test_motion_batch_rules();
		// The world's sends: appear, attack and vanish close a creature's bundle first, and a player's step leaves
		// on the next send with no tick in between.
		[[nodiscard]] static bool self_test_motion_ordering(hb::shared::db::database& world, map_service& maps);
		// HB-0282: the bag limit counts slots - stacks, worn pieces, gold, a lowered limit, the top-up rule, the
		// split mint, a partial pickup, the placement fan and the snapshot's bound.
		[[nodiscard]] static bool self_test_bag_slots(hb::shared::db::database& world, map_service& maps);
		// HB-0335: the durability update's wire and bound, the per-tick coalescing, a quiet tick, and a break.
		[[nodiscard]] static bool self_test_durability_update(hb::shared::db::database& world, map_service& maps);

		// --- HB-0395 groundwork: the fire points' probe and their tests (world_runtime_self_test_groundwork_b.cpp) ---
		enum class fire_point : std::uint8_t
		{
			item_arrived,
			item_departing,
			item_unequipped,
			gold_gaining,
			creature_rolled,
			creature_spawned,
			map_entered,
			map_left,
			boot_done,
			shutdown,
			world_second,
		};
		// One point passed: which, its cause as the enum's value, whose (a row id or an object id), how much, where.
		struct fire_point_note
		{
			fire_point point = fire_point::boot_done;
			int cause = 0;
			std::uint64_t subject = 0;
			std::int64_t amount = 0;
			std::int64_t map_id = 0;
		};
		// Records every point passed while it lives, one recording at a time.
		struct fire_point_recording
		{
			fire_point_recording();
			~fire_point_recording();
			fire_point_recording(const fire_point_recording&) = delete;
			fire_point_recording& operator=(const fire_point_recording&) = delete;

			static constexpr int any_cause = -1;
			// Notes of `point` with `cause` (any_cause: every one) from note `from` on, of `subject` unless it is 0.
			[[nodiscard]] std::size_t count(fire_point point, int cause, std::size_t from,
			                                std::uint64_t subject = 0) const;

			std::vector<fire_point_note> notes;
		};
		// The live recording, or nullptr; static, since the item points are.
		[[nodiscard]] static fire_point_recording*& active_fire_point_recording();
		static void note_fire_point(const fire_point_note& note);
		// Reserves a base-stat character holding `items` on a map tile and logs it in through admit_to_world, as a
		// world_enter_request does: the session, or null when refused. The caller reserves m_clients' room.
		client_session* self_test_log_in(std::int64_t character_id, const map_identity& map,
		                                 hb::shared::game::tile_coord tile, std::vector<stored_item> items);
		// Every way a bag row arrives or leaves passes its point once with its cause; every unequip passes the
		// funnel with its cause; both gold sources pass grant_gold.
		[[nodiscard]] static bool self_test_item_fire_points(hb::shared::db::database& world, map_service& maps);
		// Every spawn path passes on_creature_rolled (fresh rolls) and add_npc's point with its own kind.
		[[nodiscard]] static bool self_test_spawn_kinds(hb::shared::db::database& world, map_service& maps);
		// HB-0416: the map creature limit - the live count follows adds and deaths, and at the limit a fixed respawn, a
		// random group and a summon are refused; below it they proceed; a map with no row takes the default.
		[[nodiscard]] static bool self_test_map_creature_limit(hb::shared::db::database& world, map_service& maps);
		// Creature mana: the interval per creature inside its range and kept, each regen inside its percent range and
		// capped, max MP 0 untouched, nothing while asleep and nothing caught up after.
		[[nodiscard]] static bool self_test_creature_mana_regen(hb::shared::db::database& world, map_service& maps);
		// The map points once per enter and leave with their reason (login, warp, logout, shutdown), none on a
		// same-map warp; the world cadence once a second.
		[[nodiscard]] static bool self_test_map_and_world_points(hb::shared::db::database& world, map_service& maps);

		// --- HB-0395 wave 2: the script framework's self-tests (world_runtime_self_test_scripts.cpp) ---
		// Fire order across a creature's three slots and across world, map and item for a player hook; continue_chain
		// against end_chain; a reference edit seen by the next subscriber and the caller; the fast path; a throwing
		// subscriber disabling its script alone; separate instance state; teardown at remove_npc.
		[[nodiscard]] static bool self_test_script_hook_chain(hb::shared::db::database& world, map_service& maps);
		// Duplicate ids and names refused, the cardinality faults, the named-id check, a bound script's settings
		// (read all or nothing, defaults, reset) and a relink rebuilding a creature with its state carried.
		[[nodiscard]] static bool self_test_script_registry(hb::shared::db::database& world, map_service& maps);
		// The modifier roll: the type's chance, then the weights, over many seeded spawns; an ineligible modifier
		// never; a summon only summon_use ones; through roll_creature and add_npc, one instance at most.
		[[nodiscard]] static bool self_test_script_modifiers(hb::shared::db::database& world, map_service& maps);
		// A summon runs its type's entity and behavior scripts; a boss_mode creature stays awake where a plain one sleeps.
		[[nodiscard]] static bool self_test_script_flags(hb::shared::db::database& world, map_service& maps);
		// HB-0455: a summon never targets its owner's side - a script's pick, a hit from the owner (a splash's bare id
		// too), or a chase already held on them.
		[[nodiscard]] static bool self_test_summon_owner_side(hb::shared::db::database& world, map_service& maps);
		// HB-0406: the six creature modifiers - each one's effect, the 50/50 spawn split, who never takes one, the
		// status call and the Fire Strike death blast.
		[[nodiscard]] static bool self_test_entity_modifiers(hb::shared::db::database& world, map_service& maps);
		// --- HB-0395 wave 3: every catalogue hook at its fire point (world_runtime_self_test_script_hooks.cpp) ---
		// After spawn, wake and reload, on_regen (both pools) and before_despawn (each reason), with inputs and edits.
		[[nodiscard]] static bool self_test_script_hooks_creature_life(hb::shared::db::database& world, map_service& maps);
		// before_engage (cancel, a pick, a refused pick), after_engage, after_disengage, before_chase, before_attack,
		// on_attack (a swing and a spell, Q4), after_attack, attack_dodged, on_cast, after_cast and a refused cast.
		[[nodiscard]] static bool self_test_script_hooks_creature_decisions(hb::shared::db::database& world,
		                                                                    map_service& maps);
		// on_hit for each kind (the split ids), on_attack before on_hit, after_hit then before_retaliate, on_death then
		// after_kill, the death spell, player death, and end_chain skipping only the later scripts.
		[[nodiscard]] static bool self_test_script_hooks_combat(hb::shared::db::database& world, map_service& maps);
		// The player chain (world, map, worn item), gold, cast cost, regen, the item (each cancel field), map and world
		// hooks.
		[[nodiscard]] static bool self_test_script_hooks_player(hb::shared::db::database& world, map_service& maps);
		// An inert subscriber on every hook leaves the outcome unscripted; the subtitle, items and spell gaps.
		[[nodiscard]] static bool self_test_script_hooks_inert_and_gaps(hb::shared::db::database& world,
		                                                                map_service& maps);
		// --- HB-0401 / HB-0405: declared attacks and the guards (world_runtime_self_test_guards.cpp) ---
		// Declared attacks pick by the gap (the cast-first rule over those whose reach holds it), the chase stops at the
		// farthest usable reach, a critical lands as attack_type 2 with the flat bonus, a reach past the sight is clamped and counted,
		// and with no declaration the template's one swing stands.
		[[nodiscard]] static bool self_test_declared_attacks(hb::shared::db::database& world, map_service& maps);
		// The three guard types each linked to their entity script and the faction enforcer and nothing else; with the
		// cast roll forced a critical at every gap 1-4 and a spell swing (no blow) carrying Lightning at 1-6; at 7, or
		// without mana at 5, it closes in; a same-faction player who struck it takes its Lightning, a same-faction bystander's splash none.
		[[nodiscard]] static bool self_test_guard_scripts(hb::shared::db::database& world, map_service& maps);
		// HB-0410: the cyclops (critical to 3 tiles) and the hellhound (to 2) each linked to their own entity script;
		// their world data gives mana for Lightning; a critical within the reach, a spell swing carrying Lightning out
		// to 6, nothing one past it, and no cast without mana (both close in).
		[[nodiscard]] static bool self_test_beast_scripts(hb::shared::db::database& world, map_service& maps);
		// HB-0404: can_cast is false for spell 0 and without the mana; a cast that went out starts its cooldown and
		// gates can_cast until it ends; an out_of_range refusal starts or keeps it, any other refusal starts nothing;
		// the cooldowns die with the creature.
		[[nodiscard]] static bool self_test_creature_cast_cooldown(hb::shared::db::database& world, map_service& maps);
		// --- HB-0413: the combat modules and creature entity scripts (world_runtime_self_test_creature_combat.cpp) ---
		// The cast-first pick (certain, forced and seeded rolls: ~50% and the 25/50 split), the physical module's
		// bands and bonus flag, the spell module's aim past the target, the wyvern's adjacent basic swing.
		[[nodiscard]] static bool self_test_combat_modules(hb::shared::db::database& world, map_service& maps);
		// Every creature entity script bound to its creature with no fault, its boss flag and its declared attacks.
		[[nodiscard]] static bool self_test_creature_entity_scripts(hb::shared::db::database& world, map_service& maps);
		// The unicorn: neutral until struck by a player or a creature, fights back, neutral again when that ends.
		[[nodiscard]] static bool self_test_unicorn(hb::shared::db::database& world, map_service& maps);
		// The neutral guard is player-proof by rule (verdict forbidden, a swing refused, the wire bit), and a traveler
		// is never branded a criminal.
		[[nodiscard]] static bool self_test_peace_rules(hb::shared::db::database& world, map_service& maps);
		// A summon's entity_appeared names its owner's object id, a wild creature none; the two fields round-trip.
		[[nodiscard]] static bool self_test_summon_owner_stream(hb::shared::db::database& world, map_service& maps);
		// HB-0436: a worn summon_pet pendant shows its pet to the owner and its observers on the owner's tile; it
		// vanishes on unequip and death, returns on revive, is never a target, and its two wire bytes round-trip.
		[[nodiscard]] static bool self_test_pets(hb::shared::db::database& world, map_service& maps);
		// HB-0643: a worn grants_spell_while_equipped item grants its spell through equip, swap, break, drop and entry,
		// never touches the learned book, and ends an armed cast of the spell it took away.
		[[nodiscard]] static bool self_test_spell_grants(hb::shared::db::database& world, map_service& maps);
		// HB-0645: the strike gates (tool, learned, skill), depletion and respawn, the gain falloff, wear every second
		// strike, learn and unlearn, and the masteries curve unchanged by the shared lift.
		[[nodiscard]] static bool self_test_professions(hb::shared::db::database& world, map_service& maps);
		// HB-0676: the rock pool filters on a synthetic map, the cap, cluster decay and closure, one roll per spawn, the
		// tier weights (seeded), the 24 h tile cooldown, the boot decision and restore, and the depletion hook in a world.
		[[nodiscard]] static bool self_test_rocks(hb::shared::db::database& world, map_service& maps);
		// HB-0750: a static tree struck with the Hatchet: the gates, strikes per log by skill, the shared log, the fell
		// (footprint, regions, streaming), the 30-minute return in place held by a body, the catalog swap, and the
		// region rebuild's cost on the largest loaded map.
		[[nodiscard]] static bool self_test_trees(hb::shared::db::database& world, map_service& maps);
		// HB-0815: the herb pools on a synthetic map (each group's rule, the exclusions, disjoint groups), the cap, the
		// boot fill and spacing, berry clusters, claims, the respawn in area and its fallback, the three messages' wire,
		// and in a world rig every gate, each cancel, the success curve, the yield, the gain and the viewers' bundle.
		[[nodiscard]] static bool self_test_herbs(hb::shared::db::database& world, map_service& maps);
		// HB-0834: the alchemy constants and the seven messages' wire (ids, sizes, round trips, refusals); needs no world.
		[[nodiscard]] static bool self_test_alchemy_wire();
		// HB-0834: the roll curve, the B.2 loader rules, the match, and in a world rig the book (starters, unlearn,
		// relearn), the probe and its rate gate, the note, the brew gates, interrupts, a batch's consumption and gain,
		// and a discovery.
		[[nodiscard]] static bool self_test_alchemy(hb::shared::db::database& world, map_service& maps);
		// The rock tests' stand-in world: takes every tile it is offered (unless refused) and remembers what went where.
		struct self_test_rock_world
		{
			std::uint32_t next_id = 1;
			std::unordered_map<int, std::int64_t> type_at; // tile -> gameobject placed
			std::unordered_set<int> refused;
		};
		// HB-0660: placement validation (adjacent, walkable, dead_spot, bodies, objects), the one-per-owner 5 s tail, the
		// Despawn, expiry on the 1 s tick, the lifetimes bundle and the persisted rows' boot reload.
		[[nodiscard]] static bool self_test_placed_objects(hb::shared::db::database& world, map_service& maps);
		// HB-0661: the cook state machine (start, craft completion, batch, cancel, interrupt), station open gates, the
		// movement lock, recipes served, the profession curve per skill_max and the Traveler / GM learn rule.
		[[nodiscard]] static bool self_test_cooking(hb::shared::db::database& world, map_service& maps);
		// HB-0715: the fishing rules' numbers, the five messages' wire, every cast refusal, the event_seq strike table,
		// the window and its allowance, a catch (fish, wear, mastery), each interrupt and the viewers' bobber bundle.
		[[nodiscard]] static bool self_test_fishing(hb::shared::db::database& world, map_service& maps);
		// HB-0412: the owner's leaving lays every summon of theirs down dead with the kill's look and none of its pay
		// (no experience, no drop), releases their count, and the reaping despawns each as summon_owner_left.
		[[nodiscard]] static bool self_test_summon_logout(hb::shared::db::database& world, map_service& maps);
		// HB-0412: the appearance on the conjuring tick; the lifetime from summons.lifetime_minutes; the dismissal of
		// a summon whose summoner is past twice the streaming radius or on another map, swept once a second.
		[[nodiscard]] static bool self_test_summon_lifecycle(hb::shared::db::database& world, map_service& maps);
		// The nearest enemy, player or creature; a chaser re-takes a nearer one; a same-faction player only once it
		// strikes; a neutral guard hunts creatures alone and does not turn on a player who strikes it.
		[[nodiscard]] static bool self_test_faction_enforcer(hb::shared::db::database& world, map_service& maps);
		// Fires creature_before_engage for a creature starting from `start`: the chain's answer and the final target.
		struct self_test_target_fire
		{
			scripts::hook_flow flow = scripts::hook_flow::continue_chain;
			std::uint32_t target_id = 0;
		};
		[[nodiscard]] self_test_target_fire self_test_fire_before_engage(const npc& creature, std::uint32_t start);
		// HB-0326: the object messages and the gameobject_interactions blob - ids, sizes, round trips.
		[[nodiscard]] static bool self_test_object_interaction_wire();
		// HB-0326: the use gate's checks and their order, the cooldown, and "none" for faction and item.
		[[nodiscard]] static bool self_test_object_use_refusal();
		// HB-0326: on the self-test's world, a placed interactive object streams its type, opens in range, is
		// refused one tile out, closes on request and on a step away, and ignores stale requests. SKIPS, warned,
		// when no interactive object is placed.
		[[nodiscard]] static bool self_test_object_dialog(hb::shared::db::database& world, map_service& maps);
		// The first loaded map with a clear square of `field_half` tiles each way, and that square's centre.
		struct self_test_field
		{
			map_identity identity;
			hb::shared::game::tile_coord centre;
		};
		[[nodiscard]] static std::optional<self_test_field> self_test_clear_field(map_service& maps, int field_half);
		// HB-0266: one map's real population, all awake, hunting seeded players for a fixed number of ticks from a
		// fixed seed. Logs the creature AI's call counts and times as one `creature ai bench` line - the Debug
		// before/after instrument - and a hash of where every creature ended.
		[[nodiscard]] static bool self_test_creature_ai_bench(hb::shared::db::database& world, map_service& maps,
		                                                      std::string_view bench_map);
		// A whole runtime over the self-test's world, on database workers that never start: nothing is written.
		struct self_test_rig
		{
			self_test_rig(hb::shared::db::database& world, map_service& maps);
			~self_test_rig();

			item_service items;
			creature_service creatures;
			spell_service spells;
			dialogue_service dialogue;
			shop_service shops;
			spell_shop_service spell_shops;
			bool loaded = false; // every catalog loaded
			sky_service sky;
			persistence_worker writer;
			persistence_worker reader;
			std::unique_ptr<world_runtime> sim;
		};
		// A copy of the lowest castable requires_wand spell gated on the seeded wand, installed in the rig's catalog;
		// nullptr when either is missing. For the gate tests while no seeded spell names an item.
		[[nodiscard]] static const spell_definition* self_test_gate_spell_on_wand(self_test_rig& rig);
		// An entered, living player session standing on a tile of a map, as a world entry leaves it.
		client_session& self_test_enter_player(std::uint32_t object_id, std::int64_t character_id,
		                                       const map_identity& map, int x, int y);
		// HB-0898: every hand-built held row of a whole type gets a fresh uiid, as each path that makes one does.
		void self_test_link_whole(client_session& session);
		// Puts a session or a creature on another tile of its map, as a step would.
		void self_test_place(client_session& session, int x, int y);
		void self_test_place(npc& subject, int x, int y);
		// One world tick for a test: moves `now` on by `seconds`, then glides the entities and runs the creatures.
		void self_test_tick(double& now, double seconds);
		// HB-0266: the scans the tile index replaced, kept for the tests to compare it against - every player and
		// the whole map roster, in their own order.
		[[nodiscard]] bool scan_tile_occupied(std::int64_t map_id, int x, int y, std::uint32_t exclude_id) const;
		[[nodiscard]] client_session* scan_nearest_prey_player(const npc& subject, int radius,
		                                                       const prey_terms& terms);
		[[nodiscard]] npc* scan_nearest_prey_creature(const npc& subject, int radius, const prey_terms& terms);
		[[nodiscard]] bool scan_player_near(const npc& subject, int radius) const;
		// HB-0269: the roster walk sleepers_near replaced.
		[[nodiscard]] std::vector<std::uint32_t> scan_sleepers_near(const client_session& session) const;
		// Compares both for every entered player with all creatures asleep (restored after); counts the non-empty
		// answers and the largest.
		[[nodiscard]] bool sleepers_match_scan(std::size_t& compared, std::size_t& largest);
		// Does the tile index list exactly the entered, living players and the live creatures, each on its own
		// tile? Logs the first difference.
		[[nodiscard]] bool tiles_match_scan() const;
		// Do the index's three lookups answer as the scans do, for this creature where it stands?
		[[nodiscard]] bool lookups_match_scan(const npc& subject, double now);
		// A live, persisted creature on a map tile, its row as a boot read leaves it; the tests above build with it.
		[[nodiscard]] static npc self_test_creature(std::uint32_t ucid, std::int64_t map_id, int x, int y);
		// HB-0378 (user, 2026-10-06): the attack gate's cells - hostile or not, safe mode, Ctrl held - and whether
		// the swing or shot strikes; the swing and the shot tests walk the same table. The non-hostile target is NEUTRAL
		// wildlife, which Ctrl strikes even in safe mode (HB-0427); the friendly rule is may_strike's table.
		struct self_test_gate_cell
		{
			bool hostile = false;
			std::uint8_t attack_modes = 0;
			bool strikes = false;
			std::string_view label;
		};
		static constexpr std::array<self_test_gate_cell, 8> self_test_gate_cells = {{
			{true, hb::shared::net::pack_attack_modes(true, false), true, "hostile, safe on"},
			{true, hb::shared::net::pack_attack_modes(true, true), true, "hostile, safe on, Ctrl"},
			{true, hb::shared::net::pack_attack_modes(false, false), true, "hostile, safe off"},
			{true, hb::shared::net::pack_attack_modes(false, true), true, "hostile, safe off, Ctrl"},
			{false, hb::shared::net::pack_attack_modes(false, false), false, "non-hostile, safe off, no Ctrl"},
			{false, hb::shared::net::pack_attack_modes(false, true), true, "non-hostile, safe off, Ctrl"},
			{false, hb::shared::net::pack_attack_modes(true, false), false, "non-hostile, safe on, no Ctrl"},
			{false, hb::shared::net::pack_attack_modes(true, true), true, "neutral, safe on, Ctrl (HB-0427)"},
		}};
#endif

	private:
#ifdef DEF_CLAUDE_TESTING
		// One death route self_test_death_sheds_statuses drives: the kind of victim it kills, and its check line.
		struct death_path
		{
			bool creature = false;
			std::string_view what;
		};
#endif

		// What the one-tile tolerance decided: the three "the aim did not move" answers are named apart, since the
		// resolution record has to say why a spell landed where it did.
		enum class aim_tolerance_result
		{
			on_aim,           // the target is still on the tile the release named
			moved,            // within the tolerance: the aim takes the target's new tile
			beyond_tolerance, // further than the tolerance: the aim is held where it was given
			beyond_range,     // within the tolerance, but the new tile is outside cast_range_tiles
		};
		// The tolerance rule as a pure function of the aim, target, caster tiles and range; it decides only. The
		// caller must have matched the entity BY ID first, which no tile question can ask.
		[[nodiscard]] static aim_tolerance_result resolve_aim_tolerance(int aim_x, int aim_y, int target_x,
		                                                                int target_y, int caster_x, int caster_y,
		                                                                int cast_range_tiles);
		// The member of a non-zero roll_group a ticket in [1, total weight] lands on, in catalog order; returns its
		// spell_outcomes.id, or 0 with no positive weight. Pure: the ticket is the caller's randomness.
		[[nodiscard]] static int pick_roll_group_winner(const std::vector<spell_outcome_def>& outcomes,
		                                               int roll_group, int ticket);
		// The tiles one outcome lands on, from spell_outcomes.radius and the LINE columns, never the client's area
		// preview (spells.md 4.32). `sources` marks each tile impact or splash, in lockstep. Appends.
		void collect_outcome_tiles(hb::shared::game::tile_coord caster_tile, const spell_definition& spell,
		                           const spell_outcome_def& outcome, int aim_x, int aim_y,
		                           std::vector<hb::shared::game::tile_coord>& tiles,
		                           std::vector<tile_source>& sources) const;
		// --- MULTI-STRIKE (spells.md 4.48), the path collect_outcome_tiles is not on ---

		// Where a volley's scatter square sits: the caster's tile for a caster-centred target, else the aim.
		[[nodiscard]] static hb::shared::game::tile_coord multi_strike_anchor(hb::shared::game::tile_coord caster_tile,
		                                                                     const spell_outcome_def& outcome,
		                                                                     int aim_x, int aim_y);
		// Rolls a volley's strike points exactly once, feeding both beats and applications; an off-map point is
		// dropped and counted, never clamped inward. A null map drops nothing. Appends.
		void roll_strike_points(hb::shared::game::tile_coord caster_tile, const spell_outcome_def& outcome,
		                        int aim_x, int aim_y, const hb::shared::game::map_data* map,
		                        std::vector<strike_point>& strikes, int& dropped_off_map);
		// Each strike's splash square clipped to the strike_box_radius() box (PM, 2026-09-07), derived here;
		// duplicates are kept on purpose (the hit caps bound them). Each strike's own tile is its impact.
		static void collect_strike_footprint(const std::vector<strike_point>& strikes, int splash_radius,
		                                     hb::shared::game::tile_coord anchor, int scatter_radius,
		                                     std::vector<hb::shared::game::tile_coord>& tiles,
		                                     std::vector<tile_source>& sources);
		// When one beat or application is due, read by both consumers (4.4a): flight (ramped_ms) plus throw (roll
		// index x strike_step_ms), clamped to the u16 wire field with `clamped` set. Pure, for the self-test.
		[[nodiscard]] static int strike_beat_offset_ms(int ramped_ms, int roll_index, int strike_step_ms,
		                                              bool& clamped);
		// God's Hand's zone half-extent: the widest ray_impact row's radius, 0 with none (the aim tile alone).
		[[nodiscard]] static int ray_zone_radius(const spell_definition& spell);
		// God's Hand's ray_band: the corridor walk from tile 1, stopping at the first step inside the zone or past
		// length_tiles (line_length_tiles); each step tile direct, then its minor-axis sides out to side_radius as
		// splash. Every tile once, a step before a side; never the caster's tile or a zone tile. Pure. Appends.
		static void collect_ray_band_tiles(hb::shared::game::tile_coord caster_tile, int aim_x, int aim_y,
		                                   int side_radius, int zone_radius, int length_tiles,
		                                   std::vector<hb::shared::game::tile_coord>& tiles,
		                                   std::vector<tile_source>& sources);
		// The 1999 corridor: a Bresenham walk with a PLUS per step (overlaps are the mechanic), plus a splash
		// square UNIONED in (spell_outcomes.radius, 2026-09-07; 0 is the old footprint). Step tiles are impacts.
		static void collect_line_tiles(int from_x, int from_y, int to_x, int to_y,
		                               const spell_definition& spell, int splash_radius,
		                               std::vector<hb::shared::game::tile_coord>& tiles,
		                               std::vector<tile_source>& sources);
		// The tile the 1999 corridor walk reaches at `step` (1-based) from `from` toward `to`; the one walk both
		// collect_line_tiles and roll_impact_points take. A zero-length aim returns `from`.
		[[nodiscard]] static hb::shared::game::tile_coord line_step_tile(int from_x, int from_y, int to_x, int to_y,
		                                                                 int step);
		// HB-0883: an impact_line cast's impacts, rolled ONCE at the resolve from `roll` (m_impact_roll in play): one
		// per corridor step on the step tile or its minor-axis side toward the aim, then 4 picks in one of the four
		// 2x2 squares holding the aim; each lands impact_lead_ms after its ramp. Off-map impacts are dropped and counted;
		// a null map drops nothing. Appends.
		static void roll_impact_points(hb::shared::game::tile_coord caster_tile, int aim_x, int aim_y,
		                               const spell_definition& spell, const hb::shared::game::map_data* map,
		                               hb::shared::util::rng& roll, std::vector<impact_point>& impacts,
		                               int& dropped_off_map, bool& clamped);
		// Each impact's tile (direct, strike_index = the impact's index) and its splash ring of `splash_radius`;
		// repeats are kept, since every impact is its own hit. Appends.
		static void collect_impact_footprint(const std::vector<impact_point>& impacts, int splash_radius,
		                                     std::vector<hb::shared::game::tile_coord>& tiles,
		                                     std::vector<tile_source>& sources);
		// Rolls one outcome's payload: the flat range, then scaled_magnitude. Only the dice live here; the rest is
		// shared with the client's tooltip, so the two cannot disagree (spells.md 4.74).
		[[nodiscard]] int roll_outcome_magnitude(const spell_outcome_def& outcome, const stat_block& caster);
		// One outcome row's magnitude as the shared formula takes it: the unit a spell cache row carries per band.
		[[nodiscard]] static hb::shared::game::magnitude_band magnitude_band_of(const spell_outcome_def& outcome);
		// Everything roll_outcome_magnitude does after the dice, for one roll: pure and static, so the self-test
		// compares every roll of a band with the client's.
		[[nodiscard]] static int scaled_outcome_roll(const spell_outcome_def& outcome, const stat_block& caster,
		                                             int rolled);
		// The entered player / live creature standing on this tile, or nullptr. The resolver's counterpart to
		// tile_occupied, which answers only whether a tile is taken.
		[[nodiscard]] client_session* player_at(std::int64_t map_id, int x, int y);
		[[nodiscard]] npc* npc_at(std::int64_t map_id, int x, int y);
		// Sends a spell_hit to every client that knows the caster or the target, plus those two: a union of streamed
		// sets, as broadcast_attack does.
		void broadcast_spell_hit(const hb::shared::net::spell_hit& event);
		// --- a resisted non-damage outcome says so (user, 2026-09-08: *"But it should say resisted"*) ---

		// Sends spell_hit_result::resisted, amount 0, for a missed chance roll of any kind: no wire change, and the
		// client's readout rule keeps bystanders from learning of it.
		void announce_resisted(std::uint32_t cast_id, std::uint32_t caster_id, std::uint32_t target_id,
		                       int spell_id, int element, bool direct);
		// --- a rider a ward stopped is immune, not resisted (user, 2026-09-08) ---

		// An immunity is a state the victim holds, not luck, so it must not say resisted. Same wire and shape.
		void announce_immune(std::uint32_t cast_id, std::uint32_t caster_id, std::uint32_t target_id,
		                     int spell_id, int element, bool direct);
		// The one body behind the no-payload announcements; they differ only in `result`.
		void announce_no_payload(hb::shared::game::spell_hit_result result, std::uint32_t cast_id,
		                         std::uint32_t caster_id, std::uint32_t target_id, int spell_id, int element,
		                         bool direct);
		// The spell_hit a periodic status tick sends; static so the deliberate 0 cast_id, spell_id and element are
		// pinned. `applied` is the health taken, sent only above zero.
		[[nodiscard]] static hb::shared::net::spell_hit make_status_tick_hit(std::uint32_t victim_id,
		                                                                     std::uint32_t source_id,
		                                                                     int applied, bool killed);
		// The same hit for a tick a leash-pulled creature evaded: result evaded, nothing taken (HB-0272).
		[[nodiscard]] static hb::shared::net::spell_hit status_tick_evaded_hit(std::uint32_t victim_id,
		                                                                       std::uint32_t source_id);

		// Whether a tick says anything: nothing when it took no health. The sweep's only announcement, pure for
		// self_test_status_tick_sweep_rules.
		[[nodiscard]] static std::optional<hb::shared::net::spell_hit> status_tick_announcement(
			std::uint32_t victim_id, std::uint32_t source_id, int applied, bool killed);
		// What a tick takes from `current_hp` under `floor_hp`: all of it at floor 0 (burn kills), never past the
		// floor above 0 (poison's 1). `amount` is already warded. Pure.
		[[nodiscard]] static int status_tick_payable(int amount, int floor_hp, int current_hp);
		// HAS THIS PERIODIC STATUS COME DUE? Advances its clock when it has. Handed the status and the time and
		// NOTHING about who carries it, so no answer here can depend on whether the carrier is moving.
		[[nodiscard]] static bool status_tick_comes_due(active_status& live, double now);
		// Does this creature's status list tick? Alive is the whole answer; no movement gate may ever be added (a
		// chasing NPC's poison only looked stopped, paying 0 at its floor).
		[[nodiscard]] static bool creature_takes_status_ticks(const npc& subject);
		// The player's twin (spells.md 4.79): a corpse's surviving statuses keep their clocks but take no tick,
		// which apply_health_delta would read as a second kill.
		[[nodiscard]] static bool player_takes_status_ticks(const client_session& session);

		// --- statuses (.claude/design/plans/partial/spell_effects.md sect. 7) ---
		// Who carries a status list, named by both status funnels so a status hook can find its carrier (HB-0395).
		struct status_carrier
		{
			std::uint32_t id = 0;
			bool creature = false;
		};
		[[nodiscard]] static status_carrier carrier_of(const client_session& session);
		[[nodiscard]] static status_carrier carrier_of(const npc& subject);
		// Why statuses left their carrier: the removal funnel's input.
		enum class status_end_reason : std::uint8_t
		{
			expired,
			broken_by_damage,
			broken_by_cast,
			broken_by_attack,
			death,
			dispelled_by_spell,
			dispelled_by_field,
			logout, // the character left the world: statuses are never persisted, so a relog sheds them (as in 1999)
		};
		static constexpr std::size_t status_end_reason_count = 8;
		// THE ONE WAY A STATUS LEAVES ITS CARRIER (HB-0395): `remove` drops what ends by its own rule (expiry, a
		// break, death, a dispel), and this is the point that knows the carrier and the reason. True when the list
		// changed; the caller announces it.
		bool end_statuses(status_carrier carrier, std::vector<active_status>& statuses, status_end_reason reason,
		                  const std::function<bool(std::vector<active_status>&)>& remove);
		// Applies a status per exclusive_group/reapply_policy to `carrier`'s list - the one apply point; false = list
		// unchanged (a refused reapply is silent).
		// HB-0840: magnitude_min is the tick's low end (a Poisonous weapon's value_min); it follows the magnitude a
		// reapply keeps.
		bool apply_status(status_carrier carrier, std::vector<active_status>& statuses,
		                  const status_effect_definition& status, int magnitude, int duration_ms, int tick_ms,
		                  const status_source& source, double now,
		                  int magnitude_min = hb::shared::game::status_tick_roll_min);
		// Where a cast's status came from, and a field tick's (spells.md 4.74): a field's status names the field's
		// caster, with the field, placing cast and spell beside it. Pure; both resolvers build from these alone.
		[[nodiscard]] static status_source cast_status_source(const pending_cast& pending);
		[[nodiscard]] static status_source field_status_source(const ground_field& field);
		// The chain as the log prints it - "caster 5 spell 37 cast 12 field 3", every link always present and 0
		// meaning none - so one pattern finds a status's whole provenance on any apply or tick line.
		[[nodiscard]] static std::string describe_status_source(const status_source& source);
		// A tick interval in its two units (spells.md 4.78), row milliseconds and loop seconds, exact inverses on
		// every authored value; 0 is not periodic. Pure for self_test_status_effects_wire.
		[[nodiscard]] static double status_tick_seconds_of(int tick_ms);
		[[nodiscard]] static std::uint32_t status_tick_wire_ms(double tick_seconds);
		// The beat's graze: a roll scaled by the body's share of the tile, rounded to nearest with no floor. Pure.
		[[nodiscard]] static int graze_paid(int rolled, double share);
		// A status's landed magnitude (spells.md 4.78; the SQL agent's finding, 2026-09-10): at least
		// status_tick_roll_min when the row authors one, else 0. Pure.
		[[nodiscard]] static int landed_status_magnitude(int authored_max, int scaled);
		// An overwrite reapply as apply_status performs it: the arrival replaces all but the stacks. Pure.
		static void overwrite_active_status(active_status& live, int magnitude, double expires_at, double tick_seconds,
		                                    const status_source& source, double now);
		// A strongest reapply (spells.md 4.81; user, 2026-09-10: "Keep the strongest and the longest"): higher
		// magnitude and later expiry, each on its own; source and interval follow the kept magnitude. Pure.
		[[nodiscard]] static bool strongest_active_status(active_status& live, int magnitude, double expires_at,
		                                                  double tick_seconds, const status_source& source, double now);
		// A reapply by reapply_policy: apply_status's already-carried branch; an unknown code is refused and logged
		// before any cast. Returns whether anything moved.
		[[nodiscard]] static bool reapply_active_status(active_status& live, const status_effect_definition& status,
		                                                int magnitude, double expires_at, double tick_seconds,
		                                                const status_source& source, double now);
		// The refresh and stack policies; each returns whether anything moved.
		[[nodiscard]] static bool refresh_active_status(active_status& live, double expires_at);
		[[nodiscard]] static bool stack_active_status(active_status& live, int max_stacks, double expires_at);
		// A NEWLY LANDED STATUS, exactly as apply_status adds one: the step that copies the provenance onto the live
		// instance. PURE and static for the chain-of-command test.
		[[nodiscard]] static active_status fresh_active_status(int status_effect_id, int magnitude, double expires_at,
		                                                       double tick_seconds, const status_source& source,
		                                                       double now);
		// The live status already holding this one's exclusive slot, or nullptr (spells.md 4.46); read by the cast
		// gate and by apply_status, where the rule is enforced.
		[[nodiscard]] const status_effect_definition* live_exclusive_rival(
			const std::vector<active_status>& statuses, const status_effect_definition& status) const;
		// The cast gate for 4.46's "one protection at a time": true when every entity the cast's exclusive statuses
		// could reach holds that slot already. `safe_attack` is the release's mode (4.58); `why` names the pair.
		[[nodiscard]] bool exclusive_ward_blocked(client_session& caster, const spell_definition& spell,
		                                          int aim_x, int aim_y, bool safe_attack, bool force_held, double now,
		                                          std::string& why);
		// The entity_status_effects message for one entity's complete set, so stream_to can send it to one observer
		// walking into range; entries carry magnitude and tick interval in ms (spells.md 4.78).
		[[nodiscard]] static hb::shared::net::entity_status_effects build_status_effects(
			std::uint32_t object_id, const std::vector<active_status>& statuses, double now);
		// Tell every observer that knows this entity what is on it NOW - the COMPLETE current set, never a
		// delta. An empty list is how an expiry is announced; the client replaces its view wholesale.
		void broadcast_status_effects(std::uint32_t object_id, const std::vector<active_status>& statuses,
		                              double now);
		// The one per-tick status sweep: fire any due periodic tick, drop anything expired, and broadcast the
		// change. Walks only entities that HAVE a status, so it costs nothing in the common case.
		void tick_status_effects(double now);
		// One periodic tick gathered by tick_status_effects before any is paid, since a kill sheds the list.
		struct due_status_tick
		{
			int rolled = 0; // the roll, before the victim's wards
			int amount = 0; // what the wards left, so a nullified tick is distinct from an unseeded one (4.68)
			int floor_hp = 0;
			status_source source; // who applied it (spells.md 4.74); the log prints the whole chain
			std::string_view status_name; // a view into the catalog row, for the record
		};

		// --- what a status does to a number (.claude/design/plans/partial/spells.md 4.39) ---

		// HB-0770: the percent of a landed physical blow a set of statuses absorbs, SUMMED (two shields stack); the
		// resolver caps it with the item absorb.
		[[nodiscard]] int status_physical_absorb_pct(const std::vector<active_status>& statuses) const;
		// Does any status here scramble chat (jumbles_chat; Confuse Language #42)? Its own query, not a gates_of
		// field, since chat asks it alone per line and per delivery.
		[[nodiscard]] bool status_jumbles_chat(const std::vector<active_status>& statuses) const;
		// The scale statuses put on an incoming pass (1.0 none, 0.0 immune): the product of (100 - protection) / 100
		// over every row matching the pass's aspect set, so only an authored 100 reaches immunity (spells.md 4.73b).
		[[nodiscard]] static double catalog_protection_scale(const spell_service& catalog,
		                                                     const std::vector<active_status>& statuses,
		                                                     const hb::shared::game::aspect_set& carried);
		// Folds one authored protection percentage into the running remainder, clamped per row so no remainder
		// goes negative. Pure, for self_test_status_immunity_gate.
		[[nodiscard]] static double fold_protection_scale(double running, int protection_pct);
		// Does a ward this strong stop a status rider? True only at full immunity (the poison-cloud bug, user
		// 2026-09-08); `<=` because a negative remainder is already wrong. Callers add outcome_harms_subject.
		[[nodiscard]] static bool protection_blocks_status(double protection_scale);
		// Where a protection remainder meets a number (spells.md 4.68): rounded to nearest with no floor, so an
		// absolute ward leaks nothing. A quantity scales; a status is gated (user, 2026-09-08).
		[[nodiscard]] static int protection_scaled_damage(int amount, double protection_scale);

		// The other direction, Berserk (spells.md 4.50 item 18): the factor a pass this entity DEALS is scaled by
		// (damage_modifier_factor, 1.0 unchanged), a product over rows matching the set; `physical` reaches no spell.
		[[nodiscard]] static double catalog_damage_output_scale(const spell_service& catalog,
		                                                        const std::vector<active_status>& statuses,
		                                                        const hb::shared::game::aspect_set& carried);
		// Folds one authored damage factor into the running product; nothing is clamped, since damage means
		// something at zero ("deals nothing"). Pure.
		[[nodiscard]] static double fold_damage_output_factor(double running, double authored);
		// Applies a composed output factor, rounded to nearest and NOT floored at 1: the floor is the defender's
		// rule in the physical resolve, and 0.0 must still deal nothing. Pure.
		[[nodiscard]] static int scale_damage_output(int raw, double factor);

		// --- a status that ends because of something that happened to or by its carrier ---

		// Three causes, three columns (legacy world 0096 damage; 0104 cast, attack), authored per status. Each fires
		// when the world can SEE the act: a committed swing, an incantation starting, a blow landing.
		enum class status_break_cause : std::uint8_t
		{
			damage, // the carrier took a harmful blow   (breaks_on_damage)
			cast,   // the carrier began an incantation  (breaks_on_cast)
			attack, // the carrier committed an attack   (breaks_on_attack)
		};
		// Which column a cause reads, pure for the 3x3 self-test grid; an unknown cause reads false, so a new cause
		// fails toward leaving statuses alone.
		[[nodiscard]] static bool status_breaks_on(const status_effect_definition& definition,
		                                           status_break_cause cause);
		// Drops every live status whose row carries this cause's column; returns whether the list changed, to be
		// broadcast through broadcast_status_effects (the concealment reconcile). An unknown row is left alone.
		// Through end_statuses, as `carrier`'s.
		bool break_statuses_for(status_carrier carrier, std::vector<active_status>& statuses,
		                        status_break_cause cause);
		// The removal reason a break cause is reported under.
		[[nodiscard]] static status_end_reason end_reason_of(status_break_cause cause);
		// The damage cause, from both apply_health_delta overloads' harmful branch (spells.md 4.35a2). Deliberately
		// blind to who dealt the blow: your own cloud breaks a concealment too, so the self-damage guard stays off it.
		bool break_statuses_on_damage(status_carrier carrier, std::vector<active_status>& statuses, int delta);
		// Does this delta break a breaks_on_damage status? Only a negative one: a heal and a zero delta (peace-stance
		// or no-damage-zone swing) do not, the same reading as the cast cancel. Pure.
		[[nodiscard]] static bool damage_breaks_status(int delta, bool breaks_on_damage);
		// The cast cause, at the wind-up start in handle_spell_arm: below the aimless gates, above spell_cast_begin.
		// The ARM, not the spend (user, 2026-09-08): observers see the incantation start.
		bool break_statuses_on_cast(status_carrier carrier, std::vector<active_status>& statuses);
		// The attack cause, where handle_attack commits the swing: a refused swing breaks nothing, a peace-stance
		// one does.
		bool break_statuses_on_attack(status_carrier carrier, std::vector<active_status>& statuses);

		// --- a status that outlives its carrier's death (spells.md 4.79; legacy world 0116) ---

		// Does this row survive its carrier's death? Only one flagged persists_through_death; an unknown row does
		// not. Death is the end of every status, not a fourth break cause. Pure.
		[[nodiscard]] static bool status_survives_death(const status_effect_definition* definition);
		// Drops every status that does not survive death, survivors in order; returns whether the list changed.
		// Called from kill_player and kill_creature; static with the catalog passed in, for the self-test.
		[[nodiscard]] static bool shed_statuses_at_death(
			std::vector<active_status>& statuses,
			const std::function<const status_effect_definition*(int)>& status_of);
		// Death's removal as both kills make it: shed_statuses_at_death over the live catalog, through end_statuses.
		bool end_statuses_at_death(status_carrier carrier, std::vector<active_status>& statuses);

		// --- indefinite statuses: expires_at 0.0 means "until something ends it" (user, 2026-09-08) ---

		// Has this status run out? The sentinel never does; an inline `expires_at <= now` swept it within a poll.
		[[nodiscard]] static bool status_expired(double expires_at, double now);
		// Does `candidate` outlast `current`? The sentinel means later than every real deadline, so refresh and
		// stack never put a clock on an indefinite status. Pure.
		[[nodiscard]] static bool expiry_outlasts(double candidate, double current);
		// The value that MEANS indefinite, named once so no site writes a bare 0.0 and no reader has to guess.
		static constexpr double status_indefinite_expiry = 0.0;

		// --- NPC dialogue (working/reference/historical/docs/plans/npc-dialogue.md) ---
		// Opens an interaction with an in-range live interactable non-enemy creature; bad requests drop silently.
		void handle_npc_interact(client_session& session, const hb::shared::net::npc_interact_request& request);
		// The player picked an offering: `talk` enters the tree at talk_node_id; shops arrive as their own open
		// requests, and quest rows are inert until their slices land.
		void handle_npc_offering(client_session& session, const hb::shared::net::npc_offering_request& request);
		// --- paths (HB-0629): the creation set and the path NPC's choice ---
		// The archetypes as the cache serves them, so the grant is what the client was shown: parsed at boot and
		// after every cache sweep (load_archetype_roster).
		[[nodiscard]] const std::vector<hb::shared::net::archetype_cache_row>& archetype_roster() const
		{
			return m_archetype_roster;
		}
		void load_archetype_roster();
		// May an item leave this character now? False while a unit that added to its bag (a starter grant, or any
		// unit with holds_items) is still to land or be put back (logged with `what`).
		[[nodiscard]] static bool items_may_leave(const client_session& session, std::string_view what);
		// Queues the settle behind a grant's unit and counts the session pending until it runs.
		void hold_items_until_grant_settles(client_session& session);
		// HB-0845: after a holds_items unit is enqueued, each of its online characters is held behind it.
		void hold_unit_characters(const std::vector<std::int64_t>& characters);
		void settle_starter_grant(std::int64_t character_id);
		// One starter item, planned against the live bag: the units into the held stack, the new rows, and whether
		// the first new row is to be worn.
		struct starter_item_plan
		{
			const item_definition* def = nullptr;
			int topped_up = 0;
			int minted = 0;
			int new_rows = 0;
			bool wear = false;
		};
		// What a grant changed in the session, so a refused unit can take it back.
		struct starter_grant_record
		{
			std::vector<std::uint64_t> minted_row_ids;
			std::vector<item_row_change> topped_up; // row id + the units added to a held stack
			std::vector<int> spell_ids;
		};
		// Plans `set`'s items into the bag; `honour_equip` lets is_equipped rows be worn (the creation set only - path
		// items go to the bag, user 2026-10-18). False when an item is unknown or the rows do not fit under the
		// bag's ceiling (slots_under_ceiling): nothing may be granted then.
		[[nodiscard]] bool plan_starter_items(const client_session& session,
		                                      const hb::shared::net::archetype_cache_row& set, bool honour_equip,
		                                      std::vector<starter_item_plan>& plan) const;
		// Applies a plan and every listed spell the character lacks (free, INT ignored: user 2026-10-18) to the
		// session, appending the statements to `unit`. Equip refusals stay in the bag with a warning.
		// HB-0885: `creation` is every whole item's provenance (the creation set, or the chosen path).
		starter_grant_record apply_starter_grant(client_session& session,
		                                        const hb::shared::net::archetype_cache_row& set,
		                                        const std::vector<starter_item_plan>& plan, write_unit& unit,
		                                        const item_creation& creation);
		// Takes a refused grant back out of the session (the database holds none of it).
		void revert_starter_grant(std::int64_t character_id, const starter_grant_record& record, bool was_path);
		// At world entry, before the response: the granted_at_creation set(s), once, with the flag in the same unit.
		void grant_creation_set(client_session& session);
		// path_choice_request: the validated choice, granted whole or refused whole (path_choice_result).
		void handle_path_choice(client_session& session, const hb::shared::net::path_choice_request& request);
		static void send_path_choice_result(client_session& session, hb::shared::net::path_choice_outcome outcome,
		                                    std::vector<std::uint16_t> spell_ids);
		// HB-0515: a citizenship offering, confirmed on the client. A traveler at traveler_level_cap in range of the
		// officer becomes a citizen of the hall's town; every refusal has its own notice. No GM bypass.
		void handle_citizenship_request(client_session& session, const npc& officer);
		// HB-0519: a citizen at their own town's officer switches civilian <-> combatant, once per
		// city_hall.switch_cooldown_minutes; a criminal may not return to civilian. Every refusal has its notice.
		void handle_engagement_request(client_session& session, const npc& officer, std::int64_t now_unix);
		// The shared officer range check (citizenship and engagement): same map, within npc_interaction_range_tiles.
		[[nodiscard]] static bool officer_in_reach(const client_session& session, const npc& officer);
		// The faction town a map belongs to: a home map itself, else the home map among its teleport exits (a hall or
		// a shop interior); nullopt when none.
		[[nodiscard]] std::optional<hb::shared::game::faction> town_of_map(std::int64_t map_id) const;
		// One of this creature's offerings by id, or nullptr.
		[[nodiscard]] static const npc_offering* find_offering(const std::vector<npc_offering>& offerings,
		                                                       std::uint32_t offering_id);
		// The player picked a choice in the current node: branch -> move to next_node_id + npc_talk_state;
		// close -> end the conversation.
		void handle_npc_choice(client_session& session, const hb::shared::net::npc_choice_request& request);
		// A branch choice: move to its next node and send npc_talk_state; a branch to nowhere is ignored.
		void follow_talk_branch(client_session& session, std::uint32_t npc_ucid, const npc_talk_choice& choice);
		// End the session's conversation (if any): clear the state - an open shop included - and, when notify
		// is true, tell the client (npc_interact_end). notify=false only when the client is already gone.
		void end_npc_interaction(client_session& session, bool notify);
		// The player pressed Leave/Escape (npc_leave_request): ends the conversation, telling the client, only
		// when the request names the NPC this session is talking to; anything else is ignored.
		void handle_npc_leave(client_session& session, const hb::shared::net::npc_leave_request& request);
		// Force-end every session's conversation with this creature (it died/despawned).
		void end_npc_interactions_with(std::uint32_t npc_ucid);
		// Whether the session still stands within conversation range of its NPC; called after each accepted
		// move so walking away ends the conversation like the plan demands.
		void enforce_npc_interaction_range(client_session& session);

		// --- click-to-use game objects (HB-0326) ---
		// Everything the use gate decides on, gathered by handle_object_interact so the decision needs no session.
		struct object_use_input
		{
			int distance = 0;           // Chebyshev tiles from the player's tile to the object's anchor
			int level = 1;              // session.stats.level
			hb::shared::game::faction faction = hb::shared::game::faction::traveler;
			bool carries_required_item = false; // the rule's item is in the bag or worn (ignored when none is required)
			double now = 0.0;
			double ready_at = 0.0;      // when this player may next use this object (0 = never used)
		};
		// The use gate as a pure verdict: the FIRST unmet check, range -> level -> faction -> item -> cooldown, or
		// nullopt. One code fits on the wire, so the order is the rule.
		[[nodiscard]] static std::optional<hb::shared::net::notice_code> object_use_refusal(
			const gameobject_use_rule& rule, const object_use_input& input);
		// Whether the session holds at least one of item_id in the bag or worn (storage does not count).
		[[nodiscard]] static bool carries_item(const client_session& session, std::int64_t item_id);
		// Opens the object's window when every check passes; a refusal is an action_notice, a stale or forged
		// request (unknown object, not streamed, not interactive, a corpse) is dropped silently.
		void handle_object_interact(client_session& session, const hb::shared::net::object_interact_request& request,
		                            double now);
		// The player closed the window: ends it (answered with object_dialog_end) when it names the open object.
		void handle_object_dialog_close(client_session& session,
		                                const hb::shared::net::object_dialog_close_request& request);
		// Ends the open object window (if any) and, when notify is true, tells the client why.
		void end_object_dialog(client_session& session, hb::shared::net::object_dialog_end_reason reason, bool notify);
		// After each accepted step: a player beyond the type's use_range, or whose object is gone, loses the window.
		void enforce_object_dialog_range(client_session& session);

		// --- shops (.claude/design/plans/completed/shop-dialog.md) ---
		// A Shop offering picked in an open interaction, validated like a talk one: replies shop_open, sets shop_id.
		void handle_shop_open(client_session& session, const hb::shared::net::shop_open_request& request);
		// Buy N of a ware: the shop stocks it, it is buyable, the gold covers it, and the bag has room ->
		// debit gold, grant the items at full durability, snapshot the inventory.
		void handle_shop_buy(client_session& session, const hb::shared::net::shop_buy_request& request);
		// Sell an owned bag item: is_sellable, valued > 0 at this shop's buy rate, never currency -> remove it, credit the gold,
		// track a buy-back row while the pool has room, audit-log, snapshot + shop_state.
		void handle_shop_sell(client_session& session, const hb::shared::net::shop_sell_request& request);
		// One refused sale: the notice that tells the player why, and the audit line naming the refusal (HB-0133).
		void refuse_shop_sell(client_session& session, const hb::shared::net::shop_sell_request& request,
		                      hb::shared::net::notice_code notice, std::string_view reason);
		// Buy a tracked sale back at the shared marked-up price: debit gold, re-grant the items, delete the
		// row, snapshot + shop_state.
		void handle_shop_buyback(client_session& session, const hb::shared::net::shop_buyback_request& request);
		// Repair one damaged owned item (or, with repair_all, every damaged one) at the shared cost formula:
		// the shop can_repair and the gold covers it -> restore durability, debit gold, snapshot.
		void handle_shop_repair(client_session& session, const hb::shared::net::shop_repair_request& request);
		// The shop every action must run against: the session has one open AND the player is still within
		// interaction range of its NPC (re-validated per action, as the plan demands). nullptr otherwise.
		[[nodiscard]] const shop_definition* validate_shop_action(client_session& session,
		                                                          std::uint32_t npc_ucid);
		// HB-0516: the town's share of a trade total, inside the trade's own unit. The treasury keeps the fraction
		// a whole gold drops (hundredths) and adds it to the next trade; no town or no total does nothing.
		// Server-side only: nothing here reaches a client.
		// Returns the whole gold deposited (HB-0887: the caller posts it from the payer's bag to the treasury).
		std::int64_t credit_city_tax(std::optional<hb::shared::game::faction> town, std::int64_t trade_total,
		                             write_unit& unit);
		// Whole gold into a town treasury inside the trade's unit, the carry untouched (a sale's share, HB-0564).
		void deposit_town_gold(std::optional<hb::shared::game::faction> town, std::int64_t gold, write_unit& unit);
		// The stored treasury rows into memory (load_town_treasuries' half, shared with the reload self-test).
		void resume_town_treasuries(const hb::shared::db::row_set& rows);
		// HB-0527: a faction shop opens for its own faction only, and for any character in GM mode.
		[[nodiscard]] static bool shop_serves(const client_session& session, const shop_definition& shop);
		// The one faction gate for every shop request (open, buy, sell, buy-back, repair): a refusal answers with the
		// wrong-faction notice and a log line.
		[[nodiscard]] bool shop_access_allowed(client_session& session, const shop_definition& shop);
		// A shop lists and sells a faction-restricted ware to its faction, and to any character in GM mode.
		[[nodiscard]] bool shop_serves_item(const client_session& session, const item_definition& def) const;
		// HB-0588: what THIS shop pays THIS player for one unit of THIS bag item - the one price the sale credits and
		// shop_sell_offers shows (game::shop_sale_unit_offer; currency and unsellable items are never sellable).
		[[nodiscard]] hb::shared::game::shop_sale_offer sale_offer(const client_session& session,
		                                                          const hb::shared::net::inventory_item& item,
		                                                          const item_definition& def,
		                                                          const shop_definition& shop) const;
		// HB-0588: the open shop's offer for every bag item, one bundled shop_sell_offers; nothing when no shop is open.
		void send_shop_sell_offers(client_session& session);
		// Resume the town treasuries from hb_gamedata (gamedata migration 0001); a missing row reads as 0.
		void load_town_treasuries(hb::shared::db::database& gamedata);
		[[nodiscard]] static const row_shape& town_treasury_shape();
		// The character's buy-back pool (newest first, capped at the shared pool max), as the wire rows - from
		// the session's pool, which world enter loaded and every sale and buy-back keeps current.
		// Drops one shop's oldest buy-back rows (lowest sold_at, then lowest id) until `keep` of that shop remain, each
		// removal into `unit`; the count dropped (HB-0537). Every shop keeps its own pool (HB-0538).
		std::size_t trim_buyback_pool(client_session& session, int shop_id, std::size_t keep, write_unit& unit);
		[[nodiscard]] std::vector<hb::shared::net::shop_sold_row> load_buyback_rows(
			const client_session& session) const;
		// Queue a shop_state carrying the current buy-back pool (after a sell / buy-back changed it).
		void send_shop_state(client_session& session);
		// The interaction partner re-validated (alive, same map, in range), or the interaction ended and nullptr:
		// the one copy of the rule the auto-end and every shop action share.
		[[nodiscard]] const npc* in_range_interaction_partner(client_session& session);

		// --- HB-0896 the warehouse (world_runtime_warehouse.cpp; .claude/design/plans/warehouse_contracts.md) ---
		// One stored row: the wire row (location 2, positions 0) and what a bag keeps beside its rows.
		struct warehouse_row
		{
			hb::shared::net::inventory_item item;
			std::optional<hb::shared::game::item_affix_roll> affix;
			int usage_count = 0;
			// HB-0897: player_items.stored_at as the database holds it (nullopt = NULL, which orders first); a tab is
			// kept in (stored_at, row id) order, the load's order.
			std::optional<std::int64_t> stored_at;
		};
		// Puts `row` into `rows` where the load would read it: after every row with a lower (stored_at, row id).
		static void place_in_stored_order(std::vector<warehouse_row>& rows, warehouse_row row);
		// One account's storage, in memory from its first warehouse open until the last of its characters leaves:
		// every character's Character tab and the Shared tab, each in load order (a new row last). One copy per
		// account, so two of its characters in the world see the same rows.
		struct account_warehouse
		{
			std::vector<warehouse_row> shared;
			std::map<std::int64_t, std::vector<warehouse_row>> characters; // by character id
			int shared_stage = 0;           // accounts.warehouse_stage
			std::int64_t shared_holder = 0; // C.3: the character whose open warehouse holds the Shared tab; 0 = free
			// Characters whose tab left memory at a delete's "absent" (the delete may still fail): read again on their
			// next open, never shown as empty.
			std::set<std::int64_t> unloaded_characters;

			// Every list with its character (nullopt = the Shared tab).
			template <typename visit_type>
			void for_each_list(visit_type&& visit)
			{
				visit(shared, std::optional<std::int64_t>{});
				for (auto& [character_id, rows] : characters)
				{
					visit(rows, std::optional<std::int64_t>(character_id));
				}
			}
			template <typename visit_type>
			void for_each_list(visit_type&& visit) const
			{
				visit(shared, std::optional<std::int64_t>{});
				for (const auto& [character_id, rows] : characters)
				{
					visit(rows, std::optional<std::int64_t>(character_id));
				}
			}
		};
		// The bought stage goes on the wire as a u8.
		static constexpr std::int64_t warehouse_stage_ceiling = std::numeric_limits<std::uint8_t>::max();
		// A picked Warehouse offering in an open interaction: replies warehouse_open now, or once the account's storage
		// load lands.
		void handle_warehouse_open(client_session& session, const hb::shared::net::warehouse_open_request& request);
		// Bag -> tab (C.4): a stackable merges into a matching row up to its stack, the rest takes a new row.
		void handle_warehouse_store(client_session& session, const hb::shared::net::warehouse_store_request& request);
		// Tab -> bag (C.5) at a position the server picks; a stack takes what the bag's one stack has room for.
		void handle_warehouse_take(client_session& session, const hb::shared::net::warehouse_take_request& request);
		// Buy the next stage (C.6): the cost burned and the stage raised in one unit.
		void handle_warehouse_expand(client_session& session, const hb::shared::net::warehouse_expand_request& request);
		// The storage every warehouse request runs against: open, its partner in range, the account loaded. nullptr
		// (answered warehouse_not_open, or the interaction ended) otherwise.
		[[nodiscard]] account_warehouse* validate_warehouse_action(client_session& session);
		// C.3: whether `session` may change the Shared tab; claims it when it is free or its holder closed its window.
		[[nodiscard]] bool claim_shared_tab(account_warehouse& held, const client_session& session);
		// Ends the open warehouse (if any) and frees the Shared tab; `notify` sends warehouse_closed.
		void close_warehouse(client_session& session, bool notify);
		// The session leaves the world: its hold goes, and the last of its account drops the storage from memory.
		void leave_warehouse(const client_session& session);
		// Another entered session of the same account.
		[[nodiscard]] bool account_has_other_session(const client_session& session) const;
		// The rows of one tab as `session` sees them (its own Character tab, or the account's Shared tab).
		[[nodiscard]] static std::vector<warehouse_row>& warehouse_rows_of(account_warehouse& held,
		                                                                   const client_session& session,
		                                                                   hb::shared::net::warehouse_tab tab);
		// The same read-only; a Character tab the account never used reads as an empty list.
		[[nodiscard]] static const std::vector<warehouse_row>& warehouse_rows_of(const account_warehouse& held,
		                                                                         const client_session& session,
		                                                                         hb::shared::net::warehouse_tab tab);
		[[nodiscard]] static int warehouse_stage_of(const account_warehouse& held, const client_session& session,
		                                            hb::shared::net::warehouse_tab tab);
		// The rows a tab holds at `stage`: the slots of its stages 0..stage (a stage gone from the table adds nothing).
		[[nodiscard]] std::int64_t warehouse_capacity(hb::shared::net::warehouse_tab tab, int stage) const;
		[[nodiscard]] hb::shared::net::warehouse_tab_state warehouse_tab_state_of(const account_warehouse& held,
		                                                                        const client_session& session,
		                                                                        hb::shared::net::warehouse_tab tab) const;
		// One store or take unit in flight: the rows a later store or take may not touch until it lands or is put back,
		// the item types its undo may correct on a parked bag, and a whole item taken, which reaches the bag on landing.
		struct warehouse_flight
		{
			std::int64_t character_id = 0;
			std::vector<std::uint64_t> row_ids;
			std::vector<int> item_ids;
			std::optional<warehouse_row> arriving; // a whole item's row, enlisted when the unit lands
		};
		[[nodiscard]] bool warehouse_row_id_in_flight(std::uint64_t row_id) const;
		// A unit of this character holds a bag row of `item_id` (an expand never pays from units that may not exist).
		[[nodiscard]] bool warehouse_item_in_flight(std::int64_t character_id, int item_id) const;
		// Holds a unit just queued under `token`, and queues its settle behind it on the writer.
		void hold_warehouse_unit(std::uint64_t token, warehouse_flight flight);
		// The unit landed (or was refused and put back): a whole item taken joins the bag; the hold goes.
		void settle_warehouse_unit(std::uint64_t token);
		// HB-0896: a character the login server may delete - its Character tab leaves the account's memory (its units
		// burned to holder_gone) and is read again if it opens once more; a load in flight drops it on arrival.
		void forget_warehouse_character(std::int64_t account_id, std::int64_t character_id);
		// The stack units of rows by item id (affixed copies are not ledgered).
		[[nodiscard]] static std::map<int, std::int64_t> stack_units_of(const std::vector<warehouse_row>& rows);
		// One tab's warehouse_tab_update; `stage_bought` names a stage just bought (0 = none).
		void send_warehouse_tab(client_session& session, account_warehouse& held, hb::shared::net::warehouse_tab tab,
		                        std::uint8_t stage_bought);
		// Sends warehouse_open to a session whose open is set and whose account is loaded.
		void finish_warehouse_open(client_session& session);
		// The account's storage read, on the writer in queue order (one per account in flight).
		void begin_warehouse_load(const client_session& session);
		// The read's answer on the tick: the rows into memory, the storage ledger opened against them, the whole rows'
		// provenance checked, and every waiting open answered. A failed read refuses the waiting opens.
		void finish_warehouse_load(std::int64_t account_id, const stored_warehouse& loaded);
		// One stored row as the tab holds it; nullopt for an item type the catalog lacks.
		[[nodiscard]] std::optional<warehouse_row> warehouse_row_of(const stored_storage_row& stored) const;
		// A held row on the wire: its affix block, after-tax unit value and durability read against the current catalog.
		[[nodiscard]] hb::shared::net::inventory_item warehouse_wire_of(const warehouse_row& row) const;
		// A first load: every tab into memory, the whole rows checked, the storage ledger opened against them.
		void adopt_warehouse(std::int64_t account_id, const stored_warehouse& loaded, client_session& first_holder);
		// The account already loaded: each unloaded tab whose character is in the world is read again.
		void reload_unloaded_tabs(account_warehouse& held, std::int64_t account_id, const stored_warehouse& loaded,
		                          const std::vector<client_session*>& holders);
		// HB-0885 at a warehouse load: each whole row against what else links its uiid; contested ones go to the verdict.
		// HB-0898: a whole row with no link is adopted (a type a refused boot left unrecorded) or contested by the sweep.
		// HB-0898: a whole row with no link (no path made it) is quarantined whole, out of the tab, the account flagged.
		void check_warehouse_items(std::int64_t account_id, account_warehouse& held, const item_presence& presence,
		                           write_unit& fixups);
		// What a refused store, take or expand puts back in memory (the database never changed). Every bag side that
		// stays in the bag is a DELTA, so a later use, pickup or sale of the same stack composes with it.
		struct warehouse_store_undo
		{
			std::int64_t character_id = 0;
			std::int64_t account_id = 0;
			hb::shared::net::warehouse_tab tab = hb::shared::net::warehouse_tab::character;
			bag_copy source;               // the bag row as it stood (put back whole only when it left the bag)
			bool source_left_bag = false;  // the bag row went (moved or emptied); else `stored_units` left it
			std::int64_t stored_units = 0;
			std::uint64_t merged_row_id = 0;  // the row the store topped up; 0 = none
			std::uint32_t merged_units = 0; // what the top-up added (taken back as a delta)
			std::optional<std::int64_t> merged_stored_at; // the topped-up row's stored_at before (HB-0897)
			std::uint64_t added_row_id = 0;   // the row the store added to the tab; 0 = none
		};
		void revert_warehouse_store(const warehouse_store_undo& undo);
		// A refused store's units that no longer fit the bag: a storage row of their own in the tab they were sent to.
		void store_overflow(const warehouse_store_undo& undo, const item_definition& def, std::int64_t units,
		                    write_unit& fix);
		struct warehouse_take_undo
		{
			std::uint64_t token = 0; // its flight: a whole item still arriving is called off there
			std::int64_t character_id = 0;
			std::int64_t account_id = 0;
			hb::shared::net::warehouse_tab tab = hb::shared::net::warehouse_tab::character;
			warehouse_row row;            // the warehouse row as it stood
			bool whole = false;           // a whole item: it never reached the bag
			std::int64_t taken_units = 0; // a stackable: what the bag gained
			std::uint64_t minted_row_id = 0; // a stackable: the bag row the take minted (never landed); 0 = topped up
		};
		void revert_warehouse_take(const warehouse_take_undo& undo);
		struct warehouse_expand_undo
		{
			std::int64_t character_id = 0;
			std::int64_t account_id = 0;
			hb::shared::net::warehouse_tab tab = hb::shared::net::warehouse_tab::character;
			int stage_before = 0;
			int stage_after = 0;
			int cost_item_id = 0;
			std::int64_t cost_quantity = 0;
			std::vector<std::uint64_t> spent_row_ids; // stackable stacks the charge emptied
			std::vector<bag_copy> whole_rows;       // whole copies the charge consumed
		};
		void revert_warehouse_expand(const warehouse_expand_undo& undo);
		// HB-0897: a tab holding more rows than its stages give, at an open by `session`: the rows past capacity, the
		// tail of the stored order (never sorted here: the client orders its own view), go to `session` as "Items
		// returned" letters. A row in flight, held for a verdict, or past what the storage ledger holds stays for a later
		// open. Returns the letters sent; the caller pushes the unread count once for all of them.
		[[nodiscard]] std::size_t mail_warehouse_overflow(client_session& session, account_warehouse& held,
		                                                  hb::shared::net::warehouse_tab tab);
		// One letter of them (at most max_mail_attachments rows, a gold row as one of them, one gold row a letter):
		// the rows move storage -> letter in one atomic unit, held until it lands.
		void mail_warehouse_letter(client_session& session, hb::shared::net::warehouse_tab tab,
		                           std::vector<warehouse_row> rows);
		struct warehouse_overflow_undo
		{
			std::int64_t character_id = 0;
			std::int64_t account_id = 0;
			hb::shared::net::warehouse_tab tab = hb::shared::net::warehouse_tab::character;
			std::int64_t letter_id = 0;
			std::vector<warehouse_row> rows; // as they stood in the tab, in stored order
		};
		// The letter never landed: it leaves the inbox and its rows go back to the tail of their tab.
		void revert_warehouse_overflow(const warehouse_overflow_undo& undo);
		// The subject of every letter that hands back what had no room where it stood (HB-0892, HB-0897).
		static constexpr std::string_view items_returned_subject = "Items returned";
		static constexpr std::string_view warehouse_overflow_body =
			"Your warehouse held more than it has room for. These are the newest of what it held.";
		static constexpr std::string_view unit_warehouse_overflow = "warehouse overflow";
		static constexpr std::string_view job_warehouse_load = "warehouse load";
		static constexpr std::string_view job_warehouse_settle = "warehouse settle";
		static constexpr std::string_view unit_warehouse_open = "warehouse open";
		static constexpr std::string_view unit_warehouse_store = "warehouse store";
		static constexpr std::string_view unit_warehouse_take = "warehouse take";
		static constexpr std::string_view unit_warehouse_expand = "warehouse expand";
		static constexpr std::string_view unit_warehouse_revert = "warehouse revert";
		static constexpr std::string_view unit_warehouse_forget = "warehouse forget";
		static constexpr std::string_view unit_warehouse_arrival = "warehouse arrival";

		// --- the Wizard Tower magic shop (.claude/design/plans/completed/magic-shop.md sect. 8) ---
		// An in-range Spell Shop offering: sets spell_shop_id (closing an item shop), replies spell_shop_open.
		void handle_spell_shop_open(client_session& session,
		                            const hb::shared::net::spell_shop_open_request& request);
		// The player asked to learn a spell: gather spell_learn_gate_input, answer the first refusal with
		// spell_learned, or grant the spell charging spells.learn_cost (inventory_update, then spell_learned).
		void handle_spell_learn(client_session& session, const hb::shared::net::spell_learn_request& request);
		// The spell shop a learn must run against: one is open with this NPC and the player is still in range
		// (re-validated per request, ending the interaction when not). nullptr otherwise.
		[[nodiscard]] const spell_shop_definition* validate_spell_shop_action(client_session& session,
		                                                                      std::uint32_t npc_ucid);

		// --- gold + inventory mutation helpers (shared by the shop handlers) ---
		// The gold the character carries: the gold item's bag stacks only (another currency is never gold, HB-0506).
		[[nodiscard]] std::int64_t player_gold(const client_session& session) const;
		// player_gold less a sale's credit still in escrow (HB-0885): what every "can it pay" check asks.
		[[nodiscard]] std::int64_t spendable_gold(const client_session& session) const;
		// The summed bag quantity of one currency item (gold or a token), escrow included.
		[[nodiscard]] std::int64_t player_currency(const client_session& session, int currency_item_id) const;
		// player_currency less the escrow when it is gold: what any charge, drop or removal may take.
		[[nodiscard]] std::int64_t spendable_currency(const client_session& session, int currency_item_id) const;
		// HB-0885: a sale's credit is held in escrow until its unit lands (settle_shop_sale) or is refused
		// (revert_shop_sale): it shows in the bag but is never spent, dropped or mailed, so a refusal always finds it.
		[[nodiscard]] std::int64_t escrowed_gold(std::int64_t character_id) const;
		// Ends one sale's escrow; false when it already ended. Shared by the settle and the refusal.
		bool release_sale_credit(std::uint64_t token);
		void settle_shop_sale(std::uint64_t token);
#ifdef DEF_CLAUDE_TESTING
		// The self-test rig runs no worker: every sale in flight is settled as its landed unit would settle it.
		void self_test_land_shop_sales();
#endif
		// Remove `amount` gold from the character's bag stacks, in bag order, its statements appended to `unit`
		// (the caller's atomic unit). False (and untouched) when the character cannot cover it.
		// HB-0887: refused when the ledger holds less; posted to the sink under `reason`.
		bool spend_gold(client_session& session, std::int64_t amount, write_unit& unit,
		                ledger_sink reason = ledger_sink::shop_charge);
		// The same for any currency item, across all its bag stacks.
		bool spend_currency(client_session& session, int currency_item_id, std::int64_t amount, write_unit& unit,
		                    ledger_sink reason = ledger_sink::shop_charge);
		// A whole charge: the total owed per currency item id, gold included (HB-0531). Rows of one currency sum.
		using currency_charge = std::map<int, std::int64_t>;
		// What `quantity` units of a listing cost: its gold price and every other cost row, summed per currency.
		[[nodiscard]] currency_charge listing_charge(const shop_item& listing, int quantity);
		// The first currency of `charge` the character cannot cover in full, or nullopt when all are covered.
		[[nodiscard]] std::optional<int> short_currency(const client_session& session,
		                                                const currency_charge& charge) const;
		// Spends a whole charge, all or nothing: every currency is planned before any stack moves, so a shortfall
		// anywhere returns false with the session and `unit` untouched.
		bool spend_charge(client_session& session, const currency_charge& charge, write_unit& unit);
		// One currency stack a gold debit touches: what is LEFT of it afterwards (0 = spent, its row removed).
		struct gold_debit_step
		{
			std::uint64_t row_id = 0;
			std::int64_t left = 0;
		};
		// Which stacks a debit of `amount` takes and what each keeps, in bag order, touching nothing. nullopt
		// when the character cannot cover it; empty for an amount <= 0.
		[[nodiscard]] std::optional<std::vector<gold_debit_step>> plan_currency_debit(const client_session& session,
		                                                                              int currency_item_id,
		                                                                              std::int64_t amount) const;
		// Appends a planned debit's statements to `unit`: an absolute quantity per touched stack, or its removal.
		static void queue_gold_debit(const std::vector<gold_debit_step>& plan, hb::shared::util::unix_seconds now,
		                             write_unit& unit);
		// Apply a planned debit to the session's in-memory inventory.
		static void apply_gold_debit(client_session& session, const std::vector<gold_debit_step>& plan);
		// THE one way gold is gained (HB-0395): `amount` into the bag (merged into its one stack, or minted) into
		// `unit`, past on_gold_gaining with its source. Returns what was granted. The caller asks gold_fits (or the
		// bag's intake) first; a short grant is logged as an error.
		std::int64_t grant_gold(client_session& session, std::int64_t amount, gold_source source, write_unit& unit);
		// Does `amount` more gold fit the purse, whose one stack holds at most unlimited_stack_cap?
		[[nodiscard]] bool gold_fits(const client_session& session, std::int64_t amount) const;
		// Grants up to `quantity` into the bag (a stacking item, gold included, tops up its one stack to its cap,
		// or mints one stack of at most that cap when none is held; anything else one row per unit, ids from
		// `ids`, fanned), every statement appended to `unit`. Returns the count granted, which is all of it only
		// when the caller asked bag_intake_of first: the rest is NOT granted, so the caller must refuse it first.
		// Each minted row arrives with `origin`; a top-up mints none. `soulbound` (HB-0502) binds what it grants: a
		// minted row arrives bound, a topped-up stack becomes bound; a bind is never cleared here. `color_id` (HB-0603)
		// dyes each minted row (a returning dyed copy); a top-up keeps the held stack's colour.
		// HB-0840: `affix` mints an affixed copy (one row, never stacking); affix_copy_of builds it.
		// HB-0885: `identity` names a whole row's uiid (a hand-off: a fresh row id, the same link) or its origin (a mint
		// writes its provenance row first). A whole row whose uiid cannot be minted is not granted.
		static int grant_item(client_session& session, const item_definition& def, int quantity, int durability,
		                      item_id_sequences& ids, hb::shared::util::unix_seconds now, write_unit& unit,
		                      item_origin origin = item_origin::granted, bool soulbound = false,
		                      std::uint16_t color_id = 0, const std::optional<item_affix_copy>& affix = std::nullopt,
		                      const item_identity& identity = {});
		// Mints up to `rows` new rows of `quantity` units (each at most the stack cap), never joining a held stack and
		// never past the snapshot's row bound. Returns the units minted. grant_item's mint, and a multi-stack grant's.
		static int mint_item_rows(client_session& session, const item_definition& def, int quantity, int rows,
		                          int durability, item_id_sequences& ids, hb::shared::util::unix_seconds now,
		                          write_unit& unit, item_origin origin, bool soulbound, std::uint16_t color_id = 0,
		                          const std::optional<item_affix_copy>& affix = std::nullopt,
		                          const item_identity& identity = {});

		// --- durability (.claude/design/plans/completed/shop-dialog.md, phase 2a) ---
		// Wears one point off the equipped weapon after a landed hit; at 0 it auto-unequips.
		void apply_weapon_wear(client_session& session);
		// HB-0779: one bow shot; the bow wears once per combat.durability.bow_shots_per_wear shots.
		void apply_bow_shot_wear(client_session& session);
		// Wear one point off ONE random worn destructible piece after the player takes a hit.
		void apply_armor_wear(client_session& session);
		// Shared wear core: decrement by `amount` and mark the row id worn for the snapshot flush and for the tick's
		// item_durability_update; at 0 break the
		// item (queued at once, auto-unequip + notice + snapshot + observer re-skin).
		void wear_item(client_session& session, hb::shared::net::inventory_item& item, int amount);

		// --- chat (.claude/design/plans/completed/chat_system.md) ---
		// One line: validated, a token spent, broadcast to all entitled (speaker too); a failure sends chat_rejected.
		void handle_chat(client_session& session, const hb::shared::net::chat_send_request& request, double now);
		// The text gates every chat and whisper line passes (caps, empty, a '/' line, printable ASCII): nullopt and
		// `trimmed` set when the line may go, else the refusal. Pure, so say, faction and whisper share one rule.
		[[nodiscard]] static std::optional<hb::shared::net::chat_reject> check_chat_text(std::string_view raw_text,
		                                                                               std::string_view& trimmed);
		// Refuses one line: the speaker alone is told why (chat_rejected, no text). Refusals are not logged.
		static void reject_chat(client_session& session, hb::shared::net::chat_reject reason);
		// Routes a validated line: say to every observer of the speaker, faction to the speaker's side plus every
		// traveler.
		// `links` are the line's vouched item links (HB-0844), recorded for each listener queued the readable line.
		void broadcast_chat(const client_session& speaker, const hb::shared::net::chat_message& line,
		                    std::span<const std::uint32_t> links);
		// Scrambles one line (Confuse Language #42; legacy world 0101): pure and seeded, so one broadcast jumbles once.
		// Length and spaces survive (as in 1999, Game.cpp:9730), every other byte a lowercase letter.
		[[nodiscard]] static std::string jumble_chat_text(std::string_view text, std::uint32_t seed);
		// Refill this player's chat bucket for the elapsed time and take one token. False when the bucket is
		// empty, which is the rate-limit breach - the caller drops the line.
		[[nodiscard]] bool take_chat_token(client_session& session, double now);

		// --- whispers (HB-0562) ---
		// One whisper: the chat text gates and the chat token (the dead may whisper), then delivered to the named
		// online character with an echo to the sender, or answered whisper_undelivered.
		void handle_whisper(client_session& session, const hb::shared::net::whisper_send_request& request, double now);
		// The ignore hook: true when `recipient` ignores `sender` (HB-0563), who then reads as offline and none of whose
		// chat reaches the recipient.
		[[nodiscard]] static bool is_ignoring(const client_session& recipient, const client_session& sender);
		// Whether a line from `sender` is kept from `recipient`: ignored, unless the sender is in GM mode as it speaks
		// (user, 2026-10-16). Presence keeps is_ignoring alone.
		[[nodiscard]] static bool ignore_blocks_chat(const client_session& recipient, const client_session& sender);
		// Sends the two whisper_message copies: received to the recipient, the sent echo to the sender. Confuse
		// Language scrambles them as it does chat, the real text being what is logged.
		// `links` as on broadcast_chat: recorded for each end that reads its copy unscrambled.
		void deliver_whisper(client_session& sender, client_session& recipient, const std::string& text,
		                     std::span<const std::uint32_t> links);
		// A name nobody online answers to: one indexed hb_player characters read on the writer, off the tick, decides
		// no_such_character or not_online; the completion answers the sender if it is still in the world.
		void answer_offline_whisper(client_session& sender, const std::string& target_name);
		// The lookup's verdict from the characters count: 0 is no_such_character, anything else (a failed read
		// included) not_online.
		[[nodiscard]] static hb::shared::net::whisper_undelivered_reason whisper_lookup_reason(std::int64_t found);
		static void send_whisper_undelivered(client_session& sender, std::string_view target_name,
		                                     hb::shared::net::whisper_undelivered_reason reason);
		// One presence query: its own bucket (excess dropped silently), the online flag per asked name, an ignoring
		// character reading 0.
		void handle_whisper_presence_query(client_session& session,
		                                   const hb::shared::net::whisper_presence_query& query, double now);
		[[nodiscard]] bool take_presence_query_token(client_session& session, double now);
		static constexpr int presence_query_burst = 4;               // queries a burst may carry
		static constexpr double presence_query_refill_seconds = 5.0; // one back per 5 s (the client asks every 15 s)

		// --- chat item links (HB-0844; the contract is the shared token plus the two lookup messages) ---
		// The sender's line with every link token it may not carry stripped (a copy it does not hold in the bag or
		// worn, a frozen one, past max_chat_item_links distinct), re-trimmed; `links` gets the kept uiids. nullopt
		// when nothing is left, which the caller refuses as empty.
		[[nodiscard]] std::optional<std::string> keep_owned_chat_links(const client_session& sender,
		                                                               std::string_view text,
		                                                               std::vector<std::uint32_t>& links) const;
		// Notes `links` (linked by `owner`) as delivered to `recipient`: a repeat moves to the newest end, the oldest
		// past chat_links_seen_limit falls out.
		static void record_chat_links(client_session& recipient, std::int64_t owner,
		                              std::span<const std::uint32_t> links);
		// One hover: its own bucket, then the scope (delivered to the asker?), then the owner's live copy, else the
		// offline cache, else a database read answered when it lands.
		void handle_chat_item_lookup(client_session& session, const hb::shared::net::chat_item_lookup_request& request,
		                             double now);
		// The answer from the record, the world and the offline cache, the bucket aside; nullopt when the owner is
		// offline and no fresh cached read holds the copy, so the database must be read first.
		[[nodiscard]] std::optional<hb::shared::net::chat_item_lookup_result>
		chat_item_lookup_answer(const client_session& session, std::uint32_t uiid, double now) const;
		// An ok answer carrying one copy's state.
		[[nodiscard]] static hb::shared::net::chat_item_lookup_result
		lookup_result_of(std::uint32_t uiid, const hb::shared::net::inventory_item& copy);
		// The record's owner of a link this session was delivered; nullopt when it was not (or fell out).
		[[nodiscard]] static std::optional<std::int64_t> linked_owner_of(const client_session& session, std::uint32_t uiid);
		// --- the offline owner's copy (user, 2026-11-09: read once, cached chat.link_cache_seconds) ---
		// Queues the bag/worn row read on the writer for (owner, uiid), unless one is in flight; `asker` is answered
		// when it lands. One read per copy at a time, whoever asks.
		void begin_linked_copy_read(std::int64_t owner, std::uint32_t uiid, std::int64_t asker);
		// On the tick: caches the read (unless the owner came online meanwhile or it failed) and answers each asker
		// still in the world.
		void finish_linked_copy_read(std::int64_t owner, std::uint32_t uiid, const stored_linked_item& loaded);
		// A read row as the lookup answers it: ok with its state, or gone (no row, or an item type no longer served).
		[[nodiscard]] hb::shared::net::chat_item_lookup_result linked_copy_answer_of(const stored_linked_item& loaded,
		                                                                            std::uint32_t uiid) const;
		// World entry: the owner's cached copies leave, and a read in flight is not cached, so the live copy wins.
		void evict_linked_copies(std::int64_t owner);
		// Drops cached copies past their life; runs at most once per link_cache_sweep_seconds.
		void sweep_linked_copy_cache(double now);
		// Delivery (user, 2026-11-09): each linked copy's answer from the speaker's live copy, cached for
		// chat.link_precache_seconds unless it already lives longer.
		void precache_chat_links(const client_session& speaker, std::span<const std::uint32_t> links);
		// A hover answered while a precached entry lives: its life grows to chat.link_cache_seconds from `now`, once.
		void extend_linked_copy(const client_session& asker, std::uint32_t uiid, double now);
		// Logout: the leaving owner's cached copies take their last live state, so an offline hover reads no row.
		void refresh_linked_copies(const client_session& owner);
		static constexpr double link_cache_sweep_seconds = 60.0;
		[[nodiscard]] bool take_item_lookup_token(client_session& session, double now);
		// The copy with `uiid` that `holder` has in the bag or worn (what a link may name); nullptr when none.
		[[nodiscard]] static const hb::shared::net::inventory_item* held_linkable_copy(const client_session& holder,
		                                                                              std::uint32_t uiid);
		// The client keeps 500 history lines, any of which may be hovered: a count bound, not a timer, so a visible link
		// never expires; 128 x 16 bytes is about 2 KB a player.
		static constexpr std::size_t chat_links_seen_limit = 128;
		static constexpr int item_lookup_burst = 2;               // the user's rate: 2 lookups a second
		static constexpr double item_lookup_refill_seconds = 0.5; // one back per half second

		// --- the chat log (HB-0562: hb_logistics.chat_messages, every DELIVERED line, kept 7 days) ---
		// Queues one delivered line; the queue goes to the writer as one multi-row insert at the next flush.
		// `recipient` is set for a whisper only.
		void log_chat_line(const client_session& speaker, hb::shared::net::chat_channel channel, std::string_view text,
		                   const client_session* recipient);
		// chat_messages as the queue's rows carry it (the table's id is its own AUTO_INCREMENT).
		[[nodiscard]] static const row_shape& chat_messages_shape();
		// Hands the queued lines to the writer when the flush interval has passed (or `force`).
		void flush_chat_log(double now, bool force);
		// Deletes lines older than the retention on the writer, in bounded batches: at boot and hourly, and again
		// shortly after any pass that left a backlog (R47).
		void purge_old_chat_messages(double now);
		// What one purge pass did.
		struct chat_purge_pass
		{
			std::int64_t rows = 0; // deleted this pass
			bool more = false;     // stopped at the batch cap with rows still matching
			bool failed = false;   // a batch failed; the next interval tries again
		};
		// A pass whose completion never came (the job threw, or the writer abandoned it) after this long is presumed lost.
		static constexpr double chat_log_purge_stale_seconds = 15.0 * 60.0;
		// One batch: deletes up to the batch's limit rows of the given range, returns the count, 0 done, -1 failure.
		using chat_purge_batch = std::function<std::int64_t(const hb::shared::db::less_than&,
		                                                    const hb::shared::db::delete_batch&)>;
		// One pass: batches of chat_log_purge_batch_rows (oldest first, ending on the key) of sent_at < cutoff, until one
		// deletes nothing, fails, or chat_log_purge_batches_per_pass have run - so a backlog never holds the writer.
		[[nodiscard]] static chat_purge_pass run_chat_purge_pass(std::int64_t cutoff, const chat_purge_batch& remove_batch);
		// Applies a pass's result on the tick.
		// A completion for any pass but the newest (one presumed lost and replaced) is ignored.
		void finish_chat_purge(std::uint64_t pass_id, const chat_purge_pass& pass, double elapsed_ms);
		// The flush and purge clocks (monotonic seconds).
		static constexpr double chat_log_flush_seconds = 5.0;
		static constexpr double chat_log_purge_seconds = 60.0 * 60.0;
		static constexpr int chat_log_retention_days = 7;
		static constexpr std::int64_t seconds_per_day = 24 * 60 * 60;
		static constexpr std::int64_t chat_log_retention_seconds = chat_log_retention_days * seconds_per_day;
		static constexpr double chat_log_purge_backlog_seconds = 5.0; // a backlog's next pass, leaving the writer room
		static constexpr std::size_t chat_log_purge_batch_rows = 1000;
		static constexpr int chat_log_purge_batches_per_pass = 20; // at most 20,000 rows a pass
		static constexpr double chat_log_purge_costly_ms = 250.0;  // a pass slower than this is logged
		static constexpr std::string_view job_chat_log_purge = "chat log purge";
		// A burst never grows the queue past this before the timer: it flushes at once instead.
		static constexpr std::size_t chat_log_flush_rows = 256;
		static constexpr std::string_view chat_messages_table = "chat_messages";
		static constexpr std::string_view job_chat_log = "chat log";
		static constexpr std::string_view job_whisper_lookup = "whisper lookup";
		static constexpr std::string_view job_chat_link_read = "chat link read"; // HB-0844
		// HB-0634: /r's answers, hb_world localization keys the client resolves from its cache
		// contract key: the client matches it on an ok result to enter the whisper channel ({0} the recipient)
		static constexpr std::string_view reply_ok_key = "chatcmd.reply.ok";
		static constexpr std::string_view reply_message_name_key = "chatcmd.reply.param.message"; // bad_value's name
		static constexpr std::string_view reply_fail_none_key = "chatcmd.reply.fail.none";
		static constexpr std::string_view reply_fail_offline_key = "chatcmd.reply.fail.offline"; // {0} the name

		// --- friends and ignores (HB-0563; world_runtime_social.cpp) ---
		// The preloaded lists and visibility onto the session at world enter. A traveler holds no friends (its rows
		// stay stored, unused); a stored visibility outside the enum acts as the default.
		void load_social(client_session& session, const stored_character& preloaded);
		// After the enter's own messages: the full social_list to the player, and the player marked for its listeners.
		void announce_social_enter(client_session& session);
		// The session is leaving: its listeners see it go offline at the next push.
		void announce_social_leave(const client_session& session);
		// Both lists and the visibility, complete, each friend's presence as the owner may see it now.
		void send_social_list(client_session& session);
		// One add, remove or visibility change: its own bucket (excess dropped silently), validated, answered.
		void handle_social_add(client_session& session, const hb::shared::net::social_add_request& request, double now);
		void handle_social_remove(client_session& session, const hb::shared::net::social_remove_request& request,
		                          double now);
		void handle_social_visibility_set(client_session& session,
		                                  const hb::shared::net::social_visibility_set& request, double now);
		[[nodiscard]] bool take_social_request_token(client_session& session, double now);
		// The refusal an add of the resolved character earns, or nullopt when it may go. `target_side` is a
		// game::faction value.
		[[nodiscard]] static std::optional<hb::shared::net::social_reason> social_add_refusal(
			const client_session& adder, hb::shared::net::social_kind kind, std::int64_t target_id,
			std::uint8_t target_side);
		// A name nobody online answers to: one indexed hb_player characters read on the writer, off the tick; the
		// completion finishes the add if the adder is still in the world.
		void lookup_social_target(client_session& adder, hb::shared::net::social_kind kind, const std::string& name);
		// The lookup's completion on the tick: answers try_again, no_such_character or a refusal, or adds. Nothing
		// when the adder has left.
		void finish_social_lookup(std::int64_t adder_id, hb::shared::net::social_kind kind, const std::string& name,
		                          const social_lookup_result& found);
		// The database refused an add's insert (the listed character was deleted meanwhile): the entry leaves the
		// adder's lists again and the list is re-sent.
		void revert_social_entry(std::int64_t adder_id, hb::shared::net::social_kind kind, std::int64_t target_id);
		// The add itself: listed in the session, written through a unit, the list re-sent, the listeners marked.
		void add_social_entry(client_session& adder, hb::shared::net::social_kind kind, std::int64_t target_id,
		                      const std::string& target_name);
		static void send_social_result(client_session& session, hb::shared::net::social_kind kind,
		                               hb::shared::net::social_operation operation, hb::shared::net::social_reason reason,
		                               std::string_view name);
		[[nodiscard]] static bool lists_friend(const client_session& owner, std::int64_t character_id);
		// Whether `viewer` (who lists `subject`) may see that field: hidden never, added only when the subject lists
		// the viewer back, anyone when both share a faction.
		[[nodiscard]] static bool presence_field_visible(const client_session& subject, const client_session& viewer,
		                                                 hb::shared::net::social_visibility_field field);
		// One friend as `viewer` may see them; `subject` null is offline. Offline and ignoring read alike.
		[[nodiscard]] hb::shared::net::friend_presence_entry presence_seen_by(const client_session& viewer,
		                                                                     const client_session* subject,
		                                                                     const std::string& name) const;
		// Players whose presence may have changed since the last push.
		void mark_social_dirty(std::int64_t character_id);
		// Once per sim tick: owed lists first, then marks players whose level or map moved, then one friend_presence
		// per viewer holding every marked friend whose shown presence changed.
		void update_friend_presence();
		// The social request bucket: a burst of adds and removes, then one back per second.
		static constexpr int social_request_burst = 5;
		static constexpr double social_request_refill_seconds = 1.0;
		static constexpr std::string_view job_social_lookup = "social lookup";
		static constexpr std::string_view unit_social_add = "social add";
		static constexpr std::string_view unit_social_remove = "social remove";
		static constexpr std::string_view unit_social_visibility = "social visibility";

		// --- mail (HB-0605; world_runtime_mail.cpp) ---
		// An open mailbox dialog the player stands in range of: every mail request but the unread notice needs one.
		[[nodiscard]] bool mailbox_in_reach(const client_session& session) const;
		// The five requests: a bucket (send: burst 3, one per 10 s; the rest: burst 10, two per second; a dropped send
		// answers try_again, the rest drop silently), the mailbox gate, then the bodies below.
		void handle_mail_inbox_request(client_session& session, const hb::shared::net::mail_inbox_request& request,
		                               double now);
		void handle_mail_open(client_session& session, const hb::shared::net::mail_open_request& request, double now);
		void handle_mail_take(client_session& session, const hb::shared::net::mail_take_request& request, double now);
		void handle_mail_delete(client_session& session, const hb::shared::net::mail_delete_request& request,
		                        double now);
		void handle_mail_send(client_session& session, const hb::shared::net::mail_send_request& request, double now);
		[[nodiscard]] static bool take_mail_send_token(client_session& session, double now);
		[[nodiscard]] static bool take_mail_request_token(client_session& session, double now);
		// The bodies past the gate. Open marks the letter read and sends it; take moves one attachment (or the gold)
		// into the bag; delete removes a bare letter, returns a returnable one with attachments, refuses the rest.
		void open_mail_letter(client_session& session, std::uint64_t letter_id);
		void take_mail_attachment(client_session& session, const hb::shared::net::mail_take_request& request);
		void delete_mail_letter(client_session& session, std::uint64_t letter_id);
		// A send: the sender's own rules, then the recipient from its session when its mail is loaded, else one
		// lookup off the tick whose completion finishes it.
		void begin_mail_send(client_session& sender, const hb::shared::net::mail_send_request& request);
		// The text gates: printable ASCII (a body may hold up to mail_body_max_line_breaks line breaks), the byte caps
		// and the visible caps under rich_text typed_syntax. nullopt when the text may go.
		[[nodiscard]] static std::optional<hb::shared::net::mail_reason> mail_text_refusal(std::string_view subject,
		                                                                                   std::string_view body);
		// Everything a send asks of the sender alone, in the order a player meets it.
		[[nodiscard]] std::optional<hb::shared::net::mail_reason> mail_sender_refusal(
			const client_session& sender, const hb::shared::net::mail_send_request& request) const;
		// Everything a send asks of the resolved recipient: self, faction, ignore, the 30 and account-bound items.
		[[nodiscard]] std::optional<hb::shared::net::mail_reason> mail_recipient_refusal(
			const client_session& sender, const hb::shared::net::mail_send_request& request,
			const mail_recipient& recipient) const;
		[[nodiscard]] static mail_recipient mail_recipient_of(const client_session& recipient,
		                                                      const client_session& sender);
		// May this instance travel by mail? item_may_leave, or account-bound (never bound to its character) to a
		// character on the same account.
		[[nodiscard]] static bool mail_item_may_travel(const item_definition& def,
		                                               const hb::shared::net::inventory_item& instance, bool same_account);
		void lookup_mail_recipient_for(client_session& sender, const hb::shared::net::mail_send_request& request);
		// The lookup's completion on the tick: nothing when the sender left; re-checks the gate, and prefers the
		// recipient's live session (it may have entered meanwhile) over what the read saw.
		void finish_mail_lookup(std::int64_t sender_id, const hb::shared::net::mail_send_request& request,
		                        const mail_lookup_result& found);
		// Both rule sets again (the bag may have changed meanwhile), then the delivery.
		void finish_mail_send(client_session& sender, const hb::shared::net::mail_send_request& request,
		                      const mail_recipient& recipient);
		// The send itself, ONE atomic unit: the letter, the postage and gold debit, every item moved, the town's tax.
		void deliver_player_mail(client_session& sender, const hb::shared::net::mail_send_request& request,
		                         const mail_recipient& recipient);
		// The database refused a send: the letter leaves the recipient, the sender gets its items (into free places)
		// and gold back - into its session, or onto what its bag held when it left - and is answered try_again.
		void revert_mail_send(std::int64_t letter_id);
		// A send's unit landed: the sender is answered ok only now.
		void settle_mail_send(std::int64_t letter_id);
		// Player letters to `recipient_id` whose unit is still in flight (a read cannot count them yet).
		[[nodiscard]] std::size_t in_flight_player_letters(std::int64_t recipient_id) const;
		// The server's letters, past the account lookup: as many letters as the attachments and the gold need.
		// A server-authored letter's text checked like a player's: a fault is logged and the text cut to the byte caps.
		static void fit_system_text(std::string& subject, std::string& body, std::int64_t recipient_id);
		// `shared` (HB-0788), when given, takes the letter's ops instead of a unit of its own and is not queued here;
		// the id of that letter is returned (0 otherwise). It supports EXACTLY ONE letter: no items and gold within one
		// purse, else a logged error and 0 with nothing sent.
		std::int64_t deliver_system_mail(std::int64_t recipient_id, std::int64_t account_id, const std::string& subject,
		                                 const std::string& body, std::int64_t gold, const std::vector<mail_grant>& items,
		                                 mail_delivered_callback delivered, write_unit* shared = nullptr);
		// One system letter landed or was refused; its batch's caller is told once the last one is settled.
		void settle_system_letter(std::int64_t letter_id, bool refused);
		// A take's unit landed (its undo is dropped) or was refused (the bag gives back what it gained, the letter keeps
		// it, the inbox is read again).
		void settle_mail_take(std::uint64_t serial);
		void revert_mail_take(std::uint64_t serial);
		// A take from this letter is still in flight: it cannot be returned or deleted until that lands (a refusal
		// would put the take back into a letter that left).
		[[nodiscard]] bool mail_take_in_flight(std::int64_t letter_id) const;
		// Up to `amount` units of `def` out of the character's bag stack - its session, or what was parked when it
		// left - into `fix`; `unlanded_row_id` names a stack whose row never landed (re-minted with what stays). Returns
		// the units it could not find.
		// `departure` / `origin` name the fire-point cause (HB-0896 warehouse undos pass their own).
		std::int64_t withdraw_bag_units(std::int64_t character_id, std::int64_t account_id, const item_definition& def,
		                                std::int64_t amount, std::uint64_t unlanded_row_id, write_unit& fix,
		                                item_departure departure = item_departure::mailed);
		// Up to `amount` units of `def` back onto the character's bag stack, the same way; returns what did not fit.
		std::int64_t deposit_bag_units(std::int64_t character_id, std::int64_t account_id, const item_definition& def,
		                               std::int64_t amount, write_unit& fix, item_origin origin = item_origin::mailed);
		// A parked stack row holding `quantity`, inserted afresh (its earlier row never landed or was spent).
		void mint_parked_stack(std::int64_t character_id, std::int64_t account_id, const item_definition& def,
		                       std::optional<hb::shared::net::inventory_item>& parked, std::int64_t quantity,
		                       write_unit& fix);
		// At the leave, with a send or take of this character in flight: the stacks they touch are parked and
		// rewritten as they stand, so the table holds a known value whatever a refusal later finds.
		void park_mail_bag(const client_session& session);
		// The parked stacks of a character with no mail undo left are dropped.
		void release_mail_parking(std::int64_t character_id);
		// Moves a letter (with its attachments) to its sender: is_returned set, expires_at cleared, unread. `holder` is
		// the session it leaves (already taken out of it), or null when offline.
		void return_mail_letter(client_session* holder, mail_letter_record letter);
		// A return the database refused: the letter leaves the sender and goes back to its holder, never offered again.
		void revert_mail_return(std::int64_t holder_id, std::int64_t sender_id, const mail_letter_record& original);
		// A letter past its expiry whose sender is gone: it stays with its holder and stops expiring.
		void keep_expired_letter(std::int64_t holder_id, std::int64_t letter_id);
		// A letter now held by its holder_character_id: into that session's inbox (or its arrivals while the load is in
		// flight), with the unread and, at an open mailbox, the inbox pushed. Nothing for a holder not in the world.
		// `announce` false leaves the push to a caller placing many letters at once (HB-0897: one push for them all).
		void place_arrived_letter(mail_letter_record letter, bool announce = true);
		// The letter taken out of the session's inbox (or arrivals), or nullopt.
		[[nodiscard]] static std::optional<mail_letter_record> take_held_letter(client_session& session,
		                                                                        std::int64_t letter_id);
		[[nodiscard]] static mail_letter_record* find_held_letter(client_session& session, std::int64_t letter_id);
		// Returnable on delete: a player letter not yet returned whose sender is on record.
		[[nodiscard]] static bool mail_letter_returnable(const mail_letter_record& letter);
		// A unit touching these characters' rows: each character's write serial moves (so a delete barrier waits, and
		// the expiry sweep knows the letters it read may be stale), and when `settle_letter` is non-zero a read queued
		// behind it clears that letter's pending flag in `holders` and answers a send. Returns the unit's serial.
		std::uint64_t enqueue_mail_unit(write_unit unit, const std::vector<std::int64_t>& characters,
		                                const std::vector<std::int64_t>& holders, std::int64_t settle_letter);
		void settle_mail_letter(const std::vector<std::int64_t>& holders, std::int64_t letter_id);
		// A take or a delete the database refused: logged, and the inbox read again (the read is the truth).
		void reload_mail_after_refusal(std::int64_t character_id, std::string_view what);
		// At world enter: the inbox read off the tick; the completion fills the session and sends the unread count.
		void begin_mail_load(client_session& session);
		// HB-0887: `letter_balances` are the letters' ledger balances; nullopt when their read failed (left unchecked).
		void finish_mail_load(std::int64_t character_id, const stored_mail_inbox& loaded,
		                      const std::optional<std::vector<stored_balance>>& letter_balances = std::nullopt);
		// Stored rows into letters, each attachment resolved against the item catalog (an unknown item is kept, logged).
		[[nodiscard]] std::vector<mail_letter_record> attach_stored_mail(
			std::vector<mail_letter_record> letters, const std::vector<stored_mail_attachment>& attachments) const;
		// Every mail_expiry_interval_seconds: one ranged read of the letters past expires_at, off the tick. The
		// completion skips an offline holder with a mail unit queued after `sweep_serial` (the read may predate it).
		void step_mail_expiry(double now);
		void finish_mail_expiry(const stored_mail_expiry& found, std::int64_t cutoff, std::uint64_t sweep_serial);
		[[nodiscard]] bool mail_written_since(std::int64_t character_id, std::uint64_t serial) const;
		void send_mail_inbox(client_session& session);
		void send_mail_letter(client_session& session, const mail_letter_record& letter);
		// mail_unread when the count differs from the last one sent (or none was sent yet).
		static void send_mail_unread(client_session& session);
		static void send_mail_result(client_session& session, hb::shared::net::mail_operation operation,
		                             hb::shared::net::mail_reason reason, std::uint64_t letter_id,
		                             std::string_view recipient_name);
		[[nodiscard]] static std::size_t counted_player_letters(const client_session& session);
		static constexpr int mail_send_burst = 3;
		static constexpr double mail_send_refill_seconds = 10.0;
		static constexpr int mail_request_burst = 10;
		static constexpr double mail_request_refill_seconds = 0.5;
		static constexpr double mail_expiry_interval_seconds = 60.0;
		// The letters one sweep reads; a full batch sweeps again at the next pass instead of waiting the interval.
		static constexpr int mail_expiry_batch = 200;
		// Inbox reads a failed load retries before it gives up for the session (logged).
		static constexpr int mail_load_attempt_limit = 3;
		static constexpr std::string_view job_mail_lookup = "mail lookup";
		static constexpr std::string_view job_mail_load = "mail load";
		static constexpr std::string_view job_mail_settle = "mail settle";
		static constexpr std::string_view job_shop_sale_settle = "shop sale settle"; // HB-0885
		static constexpr std::string_view job_mail_expiry = "mail expiry";
		static constexpr std::string_view job_mail_account = "mail account";
		static constexpr std::string_view unit_mail_send = "mail send";
		static constexpr std::string_view unit_mail_send_revert = "mail send revert";
		static constexpr std::string_view unit_mail_system = "mail system";
		static constexpr std::string_view unit_mail_take = "mail take";
		static constexpr std::string_view unit_mail_take_revert = "mail take revert";
		static constexpr std::string_view unit_mail_park = "mail park";
		static constexpr std::string_view job_mail_take_settle = "mail take settle";
		static constexpr std::string_view job_starter_grant_settle = "starter grant settle"; // HB-0629
		static constexpr std::string_view unit_mail_delete = "mail delete";
		static constexpr std::string_view unit_mail_open = "mail open";
		static constexpr std::string_view unit_mail_return = "mail return";
		static constexpr std::string_view unit_mail_keep = "mail keep";

		// --- chat commands (HB-0478) ---
		// One command: rate limited with the chat bucket, resolved against the live rows at the caller's role, run,
		// answered to the caller alone, and audited when the caller's role is above player.
		void handle_chat_command(client_session& session, const hb::shared::net::chat_command_request& request,
		                         double now);
		// HB-0593: one dropdown query - rate limited on its own bucket (excess dropped silently), checked against the
		// live command (a held_item_ref parameter at or below the caller's effective role, else denied), answered
		// to the caller alone with the named online player's held items. Never audited.
		void handle_chat_value_query(client_session& session, const hb::shared::net::chat_value_query& query,
		                             double now);
		[[nodiscard]] bool take_value_query_token(client_session& session, double now);
		// The distinct items a session holds (bag and worn), summed per item id, flagged when any row is worn.
		[[nodiscard]] static std::vector<hb::shared::net::chat_value_entry> held_item_entries(
			const client_session& session);
		// An entered session by name, any case; nullptr when none.
		[[nodiscard]] client_session* find_session_by_name(std::string_view name);
		[[nodiscard]] const client_session* find_session_by_name(std::string_view name) const;
		// What a world-control grant (give_item) takes of `quantity`: the held stack topped up, then as many new rows
		// (stacks, or one per unit) as fit the free slots - under the force ceiling with `overfill`, else the limit.
		// The force ceiling is exactly floor(limit * 1.5) (user rule): bag_slot_ceiling's floor does not apply here.
		static constexpr int gm_force_bag_ceiling_numerator = 3;   // force overfills to 3/2 of the limit
		static constexpr int gm_force_bag_ceiling_denominator = 2;
		struct command_intake
		{
			int topped_up = 0;  // units into the held stack
			int minted = 0;     // units into new rows
			int new_rows = 0;   // the new rows those take
		};
		// `affix_id`: the placed affix whose uniqueness groups cap the grant too (HB-0843; 0 = a plain or rolled copy)
		[[nodiscard]] command_intake command_intake_of(const client_session& session, const item_definition& def,
		                                               int quantity, bool overfill, int affix_id) const;
		static constexpr int value_query_burst = 4;                // queries a burst may carry
		static constexpr double value_query_refill_seconds = 0.5;  // one query back per half second
		// Boot: registers every command class, reads hb_world roles and the command rows, and links them. A failed
		// read leaves no command live (logged); the world still serves.
		void load_chat_commands(hb::shared::db::database& world);
		// The role a session acts with: its stored level when the account is gm-available, else player.
		[[nodiscard]] static std::uint16_t effective_role(const client_session& session);
		// The role a session runs `command_id` at: effective_role, raised in Debug builds to the command's own row
		// level for a bot on a bot-granted command (HB-0732), which shows it exactly the parameters at that level.
		[[nodiscard]] std::uint16_t command_role(const client_session& session, std::uint16_t command_id) const;
#ifdef DEF_CLAUDE_TESTING
		// HB-0732: the commands a bot session may run with no GM role - the item and character tools test agents
		// set themselves up with; never /teleport, /god, /spawn, /reload or /removeitem.
		static constexpr std::array bot_granted_commands = {
			hb::shared::game::chat_command_id::create_item, hb::shared::game::chat_command_id::set_level,
			hb::shared::game::chat_command_id::set_stats, hb::shared::game::chat_command_id::learn_spell,
			hb::shared::game::chat_command_id::forget_spell};
		[[nodiscard]] static bool bot_granted(const client_session& session, std::uint16_t command_id);
#endif
		// The chat_commands cache resource for one session (resource 19 is per session): the commands at its role,
		// plus its bot grants in Debug builds.
		[[nodiscard]] std::vector<std::uint8_t> chat_commands_blob(const client_session& session) const;
		// Pushes the session's chat_commands resource as a cache_update (world enter; a role change).
		void send_chat_commands(client_session& session);
		// HB-0479, world enter: a session in GM mode is told so itself (entity_gm_mode_changed, own id, 1), once.
		void send_own_gm_mode(client_session& session);
		// HB-0723: the gm_mode byte observers are shown: gm_mode_gm, else gm_mode_bot (Debug builds), else none.
		[[nodiscard]] static std::uint8_t announced_gm_mode(const client_session& session);
		// Tells the character and everyone who sees it its announced_gm_mode (entity_gm_mode_changed).
		void announce_gm_mode(client_session& session);
#ifdef DEF_CLAUDE_TESTING
		// HB-0723 (agent_flags): sets or clears the session's bot flag and announces it. Entered sessions only.
		void handle_agent_flags(client_session& session, const hb::shared::net::agent_flags& request);
#endif
		// The audit as one atomic unit: the hb_player chat_command_log row (id `log_id`; logged_at is the column's
		// default) and a chat_command_log_items row per item the command created.
		[[nodiscard]] static write_unit chat_command_audit_unit(const client_session& session,
		                                                        const hb::shared::net::chat_command_request& request,
		                                                        chat_commands::chat_command_reason reason,
		                                                        const chat_commands::chat_command_result& detail,
		                                                        std::int64_t log_id);

		[[nodiscard]] std::size_t population() const;

		// What the data migration pass did, for a waiting /reload: the count applied, and the first refusal.
		struct migration_outcome
		{
			std::size_t applied = 0;
			std::string refusal; // empty when every schema applied (or had nothing pending)
		};
		// THE ONE WAY THE WORLD CACHE IS REFRESHED (db_off_tick P5): rebuilt on the cache reader, each changed resource
		// pushed to every client. One sweep in flight, a call meanwhile runs one more; `reason` names it in the log.
		void refresh_cache(std::string_view reason, bool apply_data_migrations = false);
		// The sweep's completion, on the tick: reloads the server's own catalogs first, then swaps the cache set in
		// and pushes what changed (HB-0253). A refused catalog keeps its cache resources back.
		void apply_cache_sweep(hb::shared::net::cache_service::rebuilt_set rebuilt, content_build content,
		                       const std::string& reason, const migration_outcome& migrations);
		// Sends one changed cache resource to the connected clients served in `locale`.
		void push_cache_update(const hb::shared::net::cache_update& update, const std::string& locale);
		// A sweep's changed resources per locale: each session gets its locale's list, one as cache_update, more as
		// cache_update_batch, split under the payload cap.
		void push_cache_updates(const hb::shared::net::cache_service::locale_updates& updates);
		// On the cache reader: applies new hb_world, then hb_gamedata data migrations, logging each verdict.
		static migration_outcome apply_new_data_migrations(hb::shared::db::connection& connection,
		                                                   const std::filesystem::path& assets_dir);
		// A /reload caller waiting on a sweep: whom to answer, and the request to echo.
		struct reload_waiter
		{
			std::uint64_t accept_sequence = 0;
			std::uint16_t command_id = 0;
			std::uint16_t request_id = 0;
		};
		// The finished sweep's answer to each of `waiters` still connected (HB-0477).
		void answer_reload_waiters(std::vector<reload_waiter> waiters, const migration_outcome& migrations,
		                           const sweep_result& result);
		// The ok / failed chat_command_result one waiter receives.
		[[nodiscard]] static hb::shared::net::chat_command_result reload_reply(const reload_waiter& waiter,
		                                                                       const migration_outcome& migrations,
		                                                                       const sweep_result& result);

		// --- live state that holds copies of a catalog, refreshed right after its swap (HB-0253) ---
		void on_content_reloaded(content_group group);
		// Every live creature takes its template's new values; one whose template row is gone keeps its copy.
		void refresh_live_creatures();
		// Observers that know one of these creatures are shown it again, so they hold what entity_appeared now carries.
		void reannounce_creatures(const std::unordered_set<std::uint32_t>& object_ids);
		// Ground items re-resolve the display id and name they hold for the log.
		void refresh_ground_items();
		// Held items take their definitions' new maximum durability; a changed bag is re-sent, and worn gear is
		// re-announced to observers (its look and slot are definitional).
		void refresh_inventories();
		// A spell the catalog no longer holds leaves every entered character's book in memory (its row stays).
		void prune_known_spells();
		// The object catalog was replaced and the maps re-applied it (HB-0330, HB-0334): region maps rebuilt where the
		// blocking moved, placements whose art changed shown again, stream radii and object dialogs re-checked, and
		// resources 7 and 8 re-supplied from it and pushed.
		void refresh_object_catalog();
		// Cache resources 7 and 8 serialized from the catalog the maps apply, so a client is served exactly what the
		// server enforces; the updates whose hash moved, for the caller to push.
		[[nodiscard]] hb::shared::net::cache_service::locale_updates supply_object_catalog_cache();
		// Which open NPC windows a reload made stale; `conversations` is every open interaction, shops included.
		struct stale_npc_windows
		{
			bool item_shops = false;
			bool spell_shops = false;
			bool conversations = false;
		};
		// Ends the interactions whose window shows a catalog that was just replaced, so each reopens on the new rows.
		void close_npc_windows(const stale_npc_windows& stale);

		// --- injected services (owned by app.cpp; outlive this runtime) ---
		hb::shared::net::cache_service m_cache; // world-enter cache authority (loc_item/effect/map/creature)
		chat_commands::chat_command_manager m_chat_commands; // HB-0478: the commands and their hb_world rows
		chat_command_extension m_chat_command_extension;     // HB-0568: a host's extra commands; empty in the game
		// The script layers (HB-0395): declared before m_scripts, which holds pointers to the state source and the
		// text sink, so the host is destroyed first.
		scripts::script_strings m_script_strings;             // every script text by id: the script_strings cache
		scripts::script_text_layer m_script_text{m_script_strings};        // creature subtitles and notices
		scripts::script_settings_files m_script_settings{m_script_strings}; // scripts/<stem>.json, polled
		scripts::script_state_store m_script_state;          // scripts/metadata/<stem>.state.json, its writer
		double m_last_script_settings_poll_seconds = 0.0;
		player_statistics_store m_statistics; // HB-0794: data/statistics/players/<character_id>.json, its writer
		map_service& m_maps;
		creature_service& m_creatures; // static creature templates + spawn definitions
		item_service& m_items;         // static base item definitions (resolves item_id -> display_id at entry)
		std::vector<hb::shared::net::mastery_cache_row> m_mastery_roster; // HB-0489, by (sort_order, id); boot only
		std::vector<hb::shared::net::archetype_cache_row> m_archetype_roster; // HB-0629, parsed per cache refresh
		std::unordered_map<int, int> m_mastery_top_step_cost; // HB-0490: masteries.top_step_cost by id; boot only
		std::vector<profession_definition> m_profession_roster; // HB-0645, by id; boot only
		std::vector<resource_area> m_resource_areas;            // HB-0645; boot only
		std::unordered_map<std::uint32_t, resource_node_state> m_resource_nodes; // HB-0645: live nodes by instance id
		std::vector<felled_tree> m_felled_trees; // HB-0750: felled static trees waiting to return
		std::vector<rock_map_settings> m_rock_settings; // HB-0676: boot only
		std::vector<rock_spawner> m_rock_spawners;      // HB-0676: one per map with rocks, built in run()
		row_id_sequence m_rock_respawn_ids;             // HB-0676: hb_gamedata rock_respawns ids, MAX + 1
		dialogue_service& m_dialogue;  // static NPC dialogue definitions (offerings / greetings / talk tree)
		shop_service& m_shops;         // static shop definitions (capability flags + buyable listings)
		spell_service& m_spells;       // static spell catalog + outcome sets + the shared status catalog
		spell_shop_service& m_spell_shops; // static spell shop definitions + their spell listings
		sky_service& m_sky;            // the server-owned day-night clock + per-map weather simulation
		persistence_worker& m_persistence; // the write-behind worker: every runtime write, and the barriers
		persistence_worker& m_cache_reader; // the cache recheck's own reader thread (the writer itself in a TESTING run)
		// The maps content constants name, resolved once at construction; 0 when hb_world lacks one.
		std::int64_t m_starting_map_id = no_map_id;     // hb::shared::game::starting_map_name
		std::int64_t m_aresden_home_map_id = no_map_id; // aresden_home_map
		std::int64_t m_elvine_home_map_id = no_map_id;  // elvine_home_map
		std::int64_t m_aresden_revival_map_id = no_map_id; // aresden_revival_map (HB-0767)
		std::int64_t m_elvine_revival_map_id = no_map_id;  // elvine_revival_map
		double m_next_jail_return_check = 0.0;             // when the next off-jail-map prisoner sweep runs
		std::int64_t m_aresden_jail_map_id = no_map_id;    // aresden_jail_map
		std::int64_t m_elvine_jail_map_id = no_map_id;     // elvine_jail_map
		// --- scripts (HB-0395): the registry and every entity's hook table. Declared after the catalogs it reads and
		// after the script layers whose pointers it holds (next to m_cache), so it is destroyed before them.
		script_bridge m_script_bridge{*this};
		scripts::script_host m_scripts; // built in the constructor, with the host's absent_reference_policy
#ifdef DEF_CLAUDE_TESTING
		bool m_resave_every_creature = false; // set_resave_every_creature
#endif

		// What a config swap moved that live state holds a copy of (HB-0311).
		struct config_swap
		{
			bool curve_moved = false;  // experience.base / exponent / curve_factor / max_level: the level table
			bool pools_moved = false;  // combat.max_hp / max_mp / max_sp: every player's maxima
			bool hunger_moved = false; // combat.hunger_max: every player's bar
		};
		// The per-level requirement table from m_leveling, with the curve logged at a few milestones.
		void rebuild_level_table();
		// apply_config's state step: the level table, every entered player's pools, hunger and level. Returns the
		// object ids the new curve levelled up. Pushes nothing.
		[[nodiscard]] std::vector<std::uint32_t> refresh_held_copies(const config_swap& swap);
		// apply_config's push step, strictly after the state: the rules if they moved, open shops closed on a rate
		// change, each player's experience, pools and hunger, and the clock if the day moved.
		void push_after_swap(const config_swap& swap, const std::vector<std::uint32_t>& levelled,
		                     const hb::shared::net::world_rules& old_rules, bool shop_moved, bool clock_moved);
		// world_rules to every entered session, logged with the count.
		void broadcast_world_rules(const hb::shared::net::world_rules& rules);
		// world_clock to every entered session, and the cadence restamped.
		void push_world_clock();
		// A map's map_weather as its players are sent it: its sky's clouds, weather and snow (HB-0905).
		[[nodiscard]] hb::shared::net::map_weather map_weather_of(std::int64_t map_id) const;
		// map_weather to each entered player whose map shows a sky or a snow depth that moved, once per map.
		void push_moved_weather();
		// HB-0751: re-evaluates the active holiday for today's date; holiday_changed to every entered session on a change.
		void refresh_holiday();

		// --- tunable config (worldserver.json): set at construction, swapped whole by apply_config on a reload ---
		combat_config m_combat;        // tunable HP/MP/SP pool formulas, hand damage, regen, caps
		leveling_config m_leveling;    // the exp-curve shape + the curve/reward multipliers
		ground_item_config m_ground;   // ground-item + inventory tunables (per-tile cap, lifetime, owner window, cap)
		creature_tuning m_creature_tuning; // the dials across every creature, and the three global factors
		player_tuning m_player_tuning;     // the arrival grace
		chat_tuning m_chat_tuning;         // the chat rate limit
		// HB-0844: linked copies by (owner character id, uiid) - the answer and when it stops answering (monotonic
		// seconds): precached at delivery, or read for an offline owner - and the reads in flight with the askers waiting
		// on each (a stale one is not cached).
		struct linked_copy_cached
		{
			hb::shared::net::chat_item_lookup_result answer;
			double expires_at_seconds = 0.0;
			bool precached = false; // still on its short delivery life: the first hover grows it to the full one
		};
		struct linked_copy_read
		{
			std::vector<std::int64_t> askers; // character ids
			bool stale = false;               // the owner entered the world while it was in flight
		};
		using linked_copy_key = std::pair<std::int64_t, std::uint32_t>;
		std::map<linked_copy_key, linked_copy_cached> m_linked_copy_cache;
		std::map<linked_copy_key, linked_copy_read> m_linked_copy_reads;
		double m_linked_copy_swept_seconds = 0.0;
		script_tuning m_script_tuning;     // the script state write cadence
		statistics_tuning m_statistics_tuning;     // HB-0794: the player statistics' flush cadence and kept sessions
		summon_tuning m_summon_tuning;     // how long a summon lasts
		city_hall_tuning m_city_hall_tuning; // HB-0519: the engagement switch cooldown
		hb::shared::game::shop_rates m_shop_rates; // shop prices, the per-mille numbers world_rules sends
		int m_city_tax_percent = 0; // HB-0516, read once at boot; server-only, never sent
		int m_buyback_pool_max = world_config::default_buyback_pool_max; // HB-0537, live
		// A town's treasury as last written: whole gold, and the carried fraction in hundredths (0..99).
		struct town_treasury
		{
			std::int64_t gold = 0;
			std::int64_t tax_remainder = 0;
		};
		std::map<hb::shared::game::faction, town_treasury> m_town_treasuries;
		level_table m_levels;          // the per-level requirement table, built from m_leveling at construction
		// The reload watcher, when the process has one (app.cpp owns it); polled between ticks.
		config_reloader* m_config_reloader = nullptr;
		double m_last_config_poll_seconds = 0.0;
		// The highest stats and level any character holds: the boot scan, raised as players enter, allocate and level.
		held_maxima m_held;

		// --- construction parameters kept for reference, and the preload -> enter-game handoff ---
		pending_entries m_pending;
		// HB-0886: accounts a /ban took this run, until an /unban frees them: a preload or a claim for one is refused
		// (the login server refuses their next request from the database)
		// account id -> the ban's end in Unix seconds (0 = none)
		std::unordered_map<std::int64_t, std::int64_t> m_banned_accounts;
		std::atomic<bool> m_stop_requested = false; // request_stop(), read by run()'s loop
		std::string m_bind_address; // the interface both listeners bind (json bind_address)
		std::uint16_t m_interserver_port = 0;
		std::uint16_t m_game_port = 0;
		std::size_t m_max_players = 0;

		// --- durable id allocators (each has its own non-overlapping range; see the base constants above) ---
		std::uint32_t m_next_object_id = 1; // 0 = no object (players count up from 1)
		// The pets a summon_pet row may name (data/pets_registry.json ids 0-5) and its tiers (0-4).
		static constexpr int pet_id_count = 6;
		static constexpr int pet_tier_count = 5;
		std::size_t m_pets_out = 0;         // pets on the map (HB-0436): 0 skips every pet test in the streaming path
		std::uint32_t m_next_creature_ucid = creature_ucid_base; // durable creature ids (own range)
		std::uint32_t m_next_ground_item_id = ground_item_id_base; // durable ground-item ids (own range)
		std::uint32_t m_next_cast_id = 1; // per-cast id tying a resolve and its hits together (0 = no cast)
		row_id_sequence m_command_log_ids; // chat_command_log.id, MAX + 1 at boot (HB-0479)
		// player_items.id, MAX + 1 at boot (db_off_tick P3, user Q5), and the uiids (HB-0898), apart
		item_id_sequences m_item_ids;
		row_id_sequence m_buyback_ids;    // buyback_history.id, the same way
		row_id_sequence m_mail_letter_ids; // mail_letters.id, the same way (HB-0605)
		row_id_sequence m_quarantine_ids;  // HB-0885: item_quarantine.id, the same way
		row_id_sequence m_flag_event_ids;  // HB-0885: flag_events.id, the same way
		row_id_sequence m_stack_correction_ids; // HB-0887: stack_corrections.id, the same way
		// HB-0887: the ledger's mirror, the accounts touched since the last settle (-> the cause in flight, 0 = none),
		// the re-writes a refused re-write left waiting, the settle's back-off end (m_now_seconds), the S6 types (item
		// id -> opened_at), the boot's stamp, the mode. The back-off keeps a refusing database from a write every pass.
		static constexpr double ledger_refusal_backoff_seconds = 30.0;
		stack_ledger m_ledger;
		std::map<ledger_key, std::int64_t> m_ledger_touched;
		std::set<ledger_key> m_ledger_rewrite;
		double m_ledger_settle_after = 0.0;
		// A left character's accounts waiting for their forget barrier; `armed` while one is queued.
		struct ledger_leaving
		{
			std::vector<ledger_account> accounts;
			bool armed = false;
		};
		std::unordered_map<std::int64_t, ledger_leaving> m_ledger_leaving;
		// HB-0890: keys a refused entry opening put back (a burned reused-id balance among them): a correction on one
		// adopts the stack and is never enforced, until a settle has checked it (re-marked if that settle is refused) or the
		// holder is loaded again.
		std::set<ledger_key> m_ledger_untrusted;
		// HB-0891: keys a refused reused-id burn put back -> the row's own write time (nullopt = an opening row). Every
		// write of one keeps that time, so the next entry still reads the row as the gone holder's, until a settle that
		// adopts it lands (its token in m_ledger_stamp_settles while queued; a write meanwhile is stamped now) or the
		// holder is loaded again or leaves the mirror.
		std::map<ledger_key, std::optional<std::int64_t>> m_ledger_kept_stamps;
		std::map<ledger_key, std::uint64_t> m_ledger_stamp_settles;
		std::uint64_t m_ledger_stamp_serial = 0;
		// HB-0890: each entry load of a bag and its pool rows takes the next generation; a leave drops the account's.
		// A refused settle re-marks a key only while its holder's generation is the one it was settled under.
		std::uint64_t m_ledger_load_serial = 0;
		std::map<ledger_account, std::uint64_t> m_ledger_load_generations;
		std::unordered_set<std::int64_t> m_ledger_letter_reads; // letters whose balance re-read is in flight
		std::unordered_map<std::int64_t, std::int64_t> m_ledger_types;
		std::int64_t m_ledger_boot_seconds = 0;
		// HB-0892 / HB-0893: the types that joined the ledger and that left it (whole now) at this boot, and those whose
		// boot unit was refused (opened or adopted lazily for the run).
		std::set<std::int64_t> m_ledger_joined;
		std::set<std::int64_t> m_whole_since_boot;
		std::set<std::int64_t> m_ledger_open_fallback;
		std::set<std::int64_t> m_whole_adopt_fallback;
		// HB-0894: the gamedata data migration that deletes every legacy whole buy-back row with no link (sold before
		// ids were kept; DEV test data); ids sort as text, so any later one counts. Until it is applied such a row is
		// adopted at entry; after, one with no link is forged and quarantined (flag kind 1).
		static constexpr std::string_view buyback_legacy_drop_migration = "0004_drop_unlinked_whole_buybacks";
		bool m_buyback_legacy_dropped = false;
		bool m_ledger_enforce = false;
		// HB-0889: the audit. Refused ledger writes seen on the tick (a read that overlapped one is read again), the
		// ledger_audits ids, the cadence (ledger.audit_minutes), and the cycle: what is left to read, the read in
		// flight, when the next read or cycle may start (m_now_seconds), and the sweep's totals for its one log line.
		std::uint64_t m_ledger_refusals = 0;
		row_id_sequence m_ledger_audit_ids;
		int m_ledger_audit_minutes = world_config::default_ledger_audit_minutes;
		// HB-0845: persistence.economy_pause_seconds; and, for the self-test, a stand-in for the worker's offline time
		double m_economy_pause_seconds = world_config::default_economy_pause_seconds;
#ifdef DEF_CLAUDE_TESTING
		std::optional<double> m_forced_offline_seconds;
		// HB-0845: the rig runs no worker, so a holds_items unit would hold its characters for good; the rig sets this
		// and a test of the hold clears it.
		bool m_self_test_units_settle_at_once = false;
#endif
		// A cycle always finishes, so the sweep always runs: a type read that fails or overlaps a refusal is tried this
		// many times, a waiting re-write holds the reads this long, and a read with no completion is given up this late
		// (its late completion, if any, is ignored by serial).
		static constexpr int ledger_audit_type_tries_max = 3;
		// a re-write gets as many back-offs as a read gets tries
		static constexpr double ledger_audit_rewrite_wait_max_seconds =
			static_cast<double>(ledger_audit_type_tries_max) * ledger_refusal_backoff_seconds;
		static constexpr double ledger_audit_job_timeout_seconds = 600.0;
		struct ledger_audit_cycle
		{
			bool running = false;
			bool listed = false;
			bool swept_held = false;
			double resume_at = 0.0; // 0: the first pass after boot
			std::deque<std::int64_t> types;
			std::map<std::int64_t, int> tries; // item id -> reads given up on this cycle
			int list_tries = 0;                // the type list's, the same way
			std::optional<double> rewrite_wait_since;
			std::deque<ledger_holder> orphan_kinds;
			// the read in flight: what it is, its serial, when it was queued
			ledger_audit_job job = ledger_audit_job::none;
			std::int64_t job_type = 0;
			std::uint64_t job_serial = 0;
			double job_since = 0.0;
			std::int64_t orphan_holders = 0;
			std::int64_t orphan_balances = 0;
			std::int64_t orphan_units = 0;
		};
		ledger_audit_cycle m_ledger_audit;
		bool m_ledger_audit_closed = false; // the loop ended: nothing more is queued
		// HB-0885: the uiids the verdict holds (refused everywhere until it lands), each uiid's re-reads after a refused
		// quarantine (cleared by a repair or an empty verdict), and every whole ground item's uiid -> its instance id.
		// The re-reads one uiid may cost before it waits for a restart.
		static constexpr int item_verdict_rereads_max = 1;
		std::unordered_set<item_uiid> m_frozen_item_uiids;
		std::unordered_map<item_uiid, int> m_item_verdict_rereads;
		std::unordered_map<item_uiid, std::uint32_t> m_ground_item_uiids;
		// HB-0885: each sale in flight (token -> its seller and credit) and each character's gold held in escrow.
		struct shop_sale_escrow
		{
			std::int64_t character_id = 0;
			std::int64_t gold = 0;
		};
		std::unordered_map<std::uint64_t, shop_sale_escrow> m_shop_sales;
		std::unordered_map<std::int64_t, std::int64_t> m_sale_escrow;
		std::uint64_t m_shop_sale_serial = 0;
		// HB-0605: the expiry sweep's clock, whether its read is in flight, and whether the last batch was full.
		double m_last_mail_expiry_seconds = 0.0;
		bool m_mail_expiry_in_flight = false;
		bool m_mail_expiry_more = false;
		// HB-0605: every mail unit in flight that a refusal must undo, kept until it lands or is refused.
		std::unordered_map<std::int64_t, mail_send_undo> m_mail_sends;  // by letter id
		std::unordered_map<std::uint64_t, mail_take_undo> m_mail_takes; // by m_mail_undo_ids
		std::unordered_map<std::int64_t, std::uint64_t> m_mail_system_letters; // letter id -> its batch
		std::unordered_map<std::uint64_t, mail_system_batch> m_mail_system_batches;
		std::uint64_t m_mail_undo_ids = 0; // the take and system-batch keys
		// The bag stacks (by item id) a character held when it left with a send or take in flight, rewritten as they
		// stood at the leave, so a refusal after it corrects them from a known value.
		std::unordered_map<std::int64_t, std::unordered_map<int, std::optional<hb::shared::net::inventory_item>>>
			m_mail_parked;
		std::unordered_map<std::int64_t, bag_slot> m_mail_parked_slots; // the free place a re-made stack takes
		// The serial of each character's last mail unit (never erased by a delete barrier); pruned by the sweep.
		std::unordered_map<std::int64_t, std::uint64_t> m_mail_written;
		// HB-0896: each loaded account's storage (by account id), and the accounts whose storage read is in flight.
		std::map<std::int64_t, account_warehouse> m_warehouses;
		std::set<std::int64_t> m_warehouse_loads;
		// Each store or take unit until it lands (by m_warehouse_unit_ids token).
		std::unordered_map<std::uint64_t, warehouse_flight> m_warehouse_in_flight;
		// Characters a delete's "absent" named while their account's storage read was in flight, dropped on arrival.
		std::map<std::int64_t, std::set<std::int64_t>> m_warehouse_forget_on_load;
		std::uint64_t m_warehouse_unit_ids = 0;
#ifdef DEF_CLAUDE_TESTING
		// Test seam (HB-0605): no mailbox is placed in the world (HB-0581), so the mail tests stand every session at one.
		bool m_self_test_mailbox_in_reach = false;
#endif
		std::uint64_t m_next_link_id = 1; // login link ids (peer_session::link_id); 0 = none

		// --- write-behind bookkeeping (db_off_tick P3) ---
		// Each player unit and barrier takes the next serial; a character's last one tells a barrier what queued after.
		std::uint64_t m_write_serial = 0;
		std::unordered_map<std::int64_t, std::uint64_t> m_character_last_write;
		// HB-0890: a preload whose character was written behind its read is read again, at most this many times (a
		// read and its queue wait measured ~30 ms p50, db_off_tick P4; the login server waits 5 s), then refused.
		static constexpr int preload_rereads_max = 2;
		// Preload tickets waiting on their barrier; a preload_cancel removes one so its completion reserves nothing.
		std::unordered_set<std::string> m_deferred_preloads;
		// HB-0900: a forced preload waits at most this long for the kicked session to close. A close takes one client
		// pump (one 50 ms tick); 2 s leaves the read and its answer most of the login server's 5 s window.
		static constexpr double force_logout_wait_seconds = 2.0;
		struct held_preload
		{
			std::uint64_t link_id = 0;
			hb::shared::net::preload_request request;
			double deadline_seconds = 0.0; // monotonic
		};
		std::vector<held_preload> m_held_preloads;
		double m_last_durability_flush_seconds = 0.0; // monotonic time of the last dirty-durability flush
		double m_last_statistics_push_seconds = 0.0;  // HB-0794: monotonic time of the last bundled statistics pass

		// --- the spell beat schedule in flight ---
		// Casts whose beats are still arriving (spells.md 4.4a); short-lived, retired by advance_pending_casts.
		// A deque, not a vector: a beat that kills an explosive creature pushes its death blast while the beat still holds
		// references into its own cast, and a push must leave every element where it is (HB-0407).
		std::deque<pending_cast> m_pending_casts;
		bool m_advancing_casts = false; // advance_pending_casts is running: a nested call leaves the work to it (HB-0407)
		// Bow shots still in the air (HB-0375); retired by resolve_pending_arrows as each lands.
		std::vector<pending_arrow> m_pending_arrows;
		// Melee swings waiting for their impact, by attacker entity id: at most one each (HB-0637; carries HB-0630's bolt).
		std::unordered_map<std::uint32_t, pending_swing> m_pending_swings;
#ifdef DEF_CLAUDE_TESTING
		// What the HB-0395 funnels last saw, for their self-tests only.
		struct funnel_record
		{
			damage_delivery last_delivery = damage_delivery::other;
			health_outcome last_outcome;
			std::array<std::size_t, status_end_reason_count> statuses_ended{}; // by status_end_reason
			status_carrier last_applied_to;
		};
		funnel_record m_funnel_record;
#endif

		// --- tick clock + the hitch report's per-phase timing ---
		// Stamped once per tick for paths with no clock parameter (accept_clients, stream_to, stream_ground_fields).
		double m_now_seconds = 0.0;
		// HB-0573: caps the build-refusal warnings a token-less peer can force; per world, so its clock is this world's.
		hb::shared::net::refusal_log_limiter m_build_refusal_log;
		// HB-0562: delivered chat lines waiting for the next flush (chat_messages rows, in its shape's column order),
		// and the flush and purge clocks (monotonic seconds; 0 = not yet).
		std::vector<hb::shared::db::value_row> m_chat_log_rows;
		double m_chat_log_flushed_seconds = 0.0;
		double m_chat_log_purged_seconds = 0.0;
		bool m_chat_log_purge_started = false;   // the boot purge has run
		bool m_chat_log_purge_in_flight = false; // a pass is queued or running on the writer
		bool m_chat_log_purge_more = false;      // the last pass left a backlog
		std::uint64_t m_chat_log_purge_pass_id = 0; // the newest queued pass
		// HB-0563: characters whose friend presence may have changed since the last push (duplicates allowed).
		std::vector<std::int64_t> m_social_dirty;
		double m_last_summon_abandon_seconds = 0.0; // monotonic time of the last summon abandonment sweep
		double m_last_despawn_seconds = 0.0; // monotonic time of the last ground-item despawn sweep
		double m_last_world_save_seconds = 0.0; // monotonic time of the last periodic world save
		double m_last_respawn_seconds = 0.0;    // monotonic time of the last respawn refill pass
		double m_last_world_second_seconds = 0.0; // monotonic time of the last world_every_second point (HB-0395)
		// HB-0390: until this the boot window is open somewhere - the last boot round's window end (HB-0647).
		double m_boot_spawn_window_end_seconds = 0.0;
		// HB-0647: rounds start window / this far apart, so at most this many windows overlap and about a third of the
		// world simulates at once instead of all of it.
		static constexpr int boot_max_overlapping_rounds = 3;
		[[nodiscard]] double boot_round_interval_seconds() const
		{
			return m_creature_tuning.boot_spawn_window_seconds / static_cast<double>(boot_max_overlapping_rounds);
		}
		// HB-0647: the creatures a later round wakes, about one full map's creature cap (decisions/server-tuning.md):
		// one 1000-creature round measured a 29-33 ms wake tick in Debug, under the 50 ms hitch warning.
		static constexpr std::size_t boot_round_creature_budget = 1000;
		// One boot round: the maps it opens, at its start, for creatures.boot_spawn_window_seconds.
		struct boot_round
		{
			double start_seconds = 0.0;
			std::vector<std::int64_t> map_ids;
			std::size_t creatures = 0; // live on its maps when the rounds were planned
			std::size_t woken = 0;     // creatures it activated when it started
		};
		std::vector<boot_round> m_boot_rounds;
		std::size_t m_boot_next_round = 0; // the first round not started yet
		std::unordered_map<std::int64_t, double> m_boot_map_start_seconds; // map id -> its round's start
		// How long after the boot window its cost line waits, so the line carries the window's close as well.
		static constexpr double boot_window_report_after_seconds = 10.0;
		struct sim_tick_cost
		{
			std::size_t ticks = 0;
			double total_seconds = 0.0;
			double max_seconds = 0.0;
		};
		// What the boot window cost the sim tick, against the seconds after it (the one boot-window log line).
		struct boot_window_cost
		{
			std::size_t activated = 0;
			sim_tick_cost inside;
			sim_tick_cost after;
			bool reported = false;
		};
		boot_window_cost m_boot_window_cost;
		double m_last_sim_seconds = 0.0;        // monotonic time of the last simulation step (gated to tick_interval)
		double m_last_cache_sweep_seconds = 0.0; // monotonic time of the last periodic cache sweep
		double m_last_clock_push_seconds = 0.0;  // monotonic time of the last world_clock broadcast
		double m_last_holiday_check_seconds = 0.0; // monotonic time of the last holiday re-evaluation (HB-0751)
		double m_last_ability_sweep_seconds = 0.0; // monotonic time of the last special ability sweep (HB-0857)
		holiday_schedule m_holidays;                // the authored windows, the GM override and the active holiday
		bool m_cache_sweep_in_flight = false;    // a sweep job is queued on the cache reader
		// HB-0840 W.9a: an items reload owes the inventories a resend, made AFTER the sweep's cache push so a new affix
		// id never reaches a client before its cache row does.
		bool m_inventory_refresh_owed = false;
		// The hb_world fingerprint each serving catalog was loaded at; the check reloads a group whose rows moved.
		content_fingerprints m_content_fingerprints{};
		// Template ids already logged as gone while creatures of theirs live on: one line each, not one a check.
		std::unordered_set<int> m_orphaned_creature_ids;
		// A refresh asked for while a sweep was in flight, by this reason; it runs once that sweep lands.
		std::optional<std::string> m_cache_sweep_follow_up;
		bool m_cache_sweep_follow_up_migrates = false; // the waiting refresh also applies data migrations
		// /reload callers (HB-0477): those the in-flight migrating sweep answers, and those the next one will.
		std::vector<reload_waiter> m_reload_waiters_in_flight;
		std::vector<reload_waiter> m_reload_waiters_next;
		std::filesystem::path m_assets_dir;            // set_assets_dir; data migrations live under it
		test_spawns_file m_test_spawns_file;           // set_test_spawns_file; nullopt = no test spawns (HB-0582)
		// What the last tick spent per phase before servicing clients, in seconds, for the hitch warning in
		// service_clients; 0 for a phase that did not run.
		double m_phase_sim_seconds = 0.0;
		double m_phase_cache_seconds = 0.0;
		double m_phase_sky_seconds = 0.0;
		double m_phase_resolver_seconds = 0.0;
		double m_phase_persistence_seconds = 0.0;

#ifdef DEF_CLAUDE_TESTING
		// How often the live world's tile index is checked against a full scan, and when it last was.
		static constexpr double tile_index_check_interval_seconds = 60.0;
		double m_last_tile_check_seconds = 0.0;
#endif
		// What the creature AI's costly parts have spent (HB-0265): the creature-ai bench and its tests quote it.
		struct creature_ai_cost
		{
			std::size_t search_calls = 0;     // nearest_player + nearest_hostile_npc
			double search_seconds = 0.0;
			std::size_t path_calls = 0;       // find_path
			double path_seconds = 0.0;
			double path_max_seconds = 0.0;    // the slowest single search
			std::size_t path_nodes = 0;       // nodes expanded, all searches
			std::size_t path_max_nodes = 0;   // the most one search expanded
			std::size_t path_budget_hits = 0; // searches that spent the whole node budget
			std::size_t path_unreachable = 0; // searches toward a goal known unreachable, on the short budget
			std::size_t occupancy_calls = 0;  // tile_occupied
			double occupancy_seconds = 0.0;
			std::size_t chase_give_ups = 0;   // chases the give-up clock ended (HB-0278)
		};
		creature_ai_cost m_report_ai;

		// --- creature respawn + rng bookkeeping ---
		// Per-spawn respawn countdown: spawn_id -> earliest time its next instance may roll (absent = at limit).
		std::unordered_map<int, double> m_spawn_respawn_time;
		hb::shared::util::rng m_roll; // the one creature rng: stat rolls, spawn tiles, wander goals + stays
		bool m_drop_gold_missing_logged = false; // HB-0875: a missing gold item is logged once, not per kill
		std::vector<pending_secondary_drop> m_pending_secondary_drops; // HB-0875 4.5a: kills awaiting their secondary
		// Creature mana regen's own rolls (HB-0395), apart so they never move the sequence m_roll's seeds replay.
		hb::shared::util::rng m_mana_roll;
		// The attack pick's own rolls (HB-0413: the cast roll, the swing pick, a random aim), apart so they never move
		// the sequence m_roll's seeds replay.
		hb::shared::util::rng m_attack_roll;
		// The rock spawner's own rolls (HB-0676), apart so they never move the sequence m_roll's seeds replay.
		hb::shared::util::rng m_rock_roll;
		// The creature drops' own rolls (HB-0875), apart so they never move the sequence m_roll's seeds replay.
		hb::shared::util::rng m_drop_roll;
		// The impact_line impact lists' own rolls (HB-0883), apart so they never move the sequence m_roll's seeds replay.
		hb::shared::util::rng m_impact_roll;
#ifdef DEF_CLAUDE_TESTING
		std::optional<int> m_forced_attack_roll; // the self-tests' cast roll (0..99) in place of m_attack_roll's
		std::optional<bool> m_forced_herb_success; // HB-0815: the self-tests' gather outcome in place of the roll
#endif

		// --- network listeners + live entity populations ---
		hb::shared::net::tcp_listener m_interserver_listener;
		std::vector<peer_session> m_peers;
		hb::shared::net::tcp_listener m_game_listener;
		std::vector<client_session> m_clients;
		std::vector<npc> m_npcs;
		std::unordered_map<std::uint32_t, std::size_t> m_npc_slots; // object id -> index in m_npcs
		// Who is awake, dead or summoned, each map's roster, and the save cycle; ids only.
		creature_activity m_activity;
		// Who stands on which tile: entered, living players and live creatures (sync_tile).
		tile_index m_tiles;
		// The creature pathfinder's working storage, reused by every search (the tick is single-threaded).
		hb::shared::game::path_scratch m_path_scratch;
		// Each loaded map's connected walkable regions, built once at boot: maps are static.
		std::unordered_map<std::int64_t, hb::shared::game::region_map> m_regions_by_id;
		std::uint64_t m_accept_sequence = 0; // stamps client_session::accept_sequence
		std::unordered_map<std::int64_t, const hb::shared::game::map_data*> m_map_data_by_id; // loaded maps
		std::unordered_map<int, int> m_alive_per_spawn; // spawn id -> living instances (a corpse does not count)
		// HB-0391: per map with a random spawn rule, its countdown and its living random spawns (followers included).
		std::unordered_map<std::int64_t, double> m_random_respawn_time;
		std::unordered_map<std::int64_t, int> m_random_alive_per_map;
		// HB-0416: per map, every living non-player creature (any kind); kept at add and death, never recounted.
		std::unordered_map<std::int64_t, int> m_creatures_per_map;
		int m_npc_activation_radius_tiles = npc_activation_radius_tiles;
#ifdef DEF_CLAUDE_TESTING
		bool m_activation_radius_overridden = false; // set_npc_activation_radius: a reload leaves the override alone
#endif
		// Id snapshots the creature sweeps walk, so a kill or a wake mid-sweep never moves the list underfoot.
		std::vector<std::uint32_t> m_tick_ids;
		std::vector<std::uint32_t> m_status_ids;
		std::vector<std::uint32_t> m_sleep_ids;
		std::vector<std::uint32_t> m_reap_ids;
		std::vector<std::uint32_t> m_dismiss_ids; // summons due to be dismissed this reaping pass

		// --- ground items + ground fields (gamedata.ground_items; fields are in-memory only) ---
		std::vector<ground_item> m_ground_items; // live items lying on the world's tiles (gamedata.ground_items)
		// --- PERSISTENT GROUND FIELDS (ground_fields.md 3). Purely in memory - no gamedata table. ---
		std::vector<ground_field> m_ground_fields;
		std::vector<ground_field_cell> m_ground_field_cells;
		std::uint32_t m_next_field_id = ground_field_id_base;
		std::uint32_t m_next_field_cell_id = ground_field_cell_id_base;
		// One field hits one entity at most once per sweep (ground_fields.md 6c), the straddle cap, keyed by
		// pack_field_hit_key; a member so the 20 Hz sweep does not allocate. The cast-scoped caps do not apply.
		std::unordered_set<std::uint64_t> m_field_hits_this_sweep;
	};

} // namespace hb::server
