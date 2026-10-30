#pragma once

#include "atomic_file_writer.h"

#include "shared/util/claude_testing.h"
#include "shared/util/unix_time.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// THE PLAYER STATISTICS (HB-0794, plan player_statistics.md): per character, what it did - lifetime totals, the session in
// progress and its last few closed sessions - in one file, <assets>/data/statistics/players/<character_id>.json. The
// tick only counts (one array or hash increment per tap); a writer thread owns the files and the lifetime totals,
// and every write is one atomic whole-file rewrite, so lifetime and session never disagree after a crash.

namespace hb::server
{

	// Stat ids (the file's "stats" pairs). Append only: an id is never reused or renumbered.
	enum class statistic : std::uint8_t
	{
		creature_kills = 1,           // creatures this character was credited with killing (credit_creature_kill)
		experience_gained = 2,        // experience banked from play (a GM or test grant is not counted)
		deaths_by_creature = 3,       // deaths whose killing blow came from a creature
		deaths_by_player = 4,         // deaths whose killing blow came from another player
		deaths_other = 5,             // any other death (own field or spell, a debug kill)
		gold_gained = 6,              // gold into the purse: pickups, sales, level gold (no GM grants)
		gold_spent = 7,               // gold out of the purse through any debit: shops, fees, postage, mailed gold
		player_kills = 8,             // other players this character killed (self-harm excluded)
		seconds_played = 9,           // wall-clock seconds in the world
		tiles_traversed = 10,         // accepted steps, walked or run; warps and map moves never count
		tiles_run = 11,               // the run share of tiles_traversed
		gold_picked_up = 12,          // gold picked up from the ground (also inside gold_gained)
		levels_gained = 13,           // levels reached through play
		damage_dealt_creatures = 14,  // HP this character took off creatures
		damage_dealt_players = 15,    // HP this character took off other players
		damage_taken_creatures = 16,  // HP this character lost to creatures
		damage_taken_players = 17,    // HP this character lost to other players
		physical_hits = 18,           // melee swings and arrows that landed
		physical_misses = 19,         // melee swings and arrows that missed, were dodged or were blocked
		critical_hits = 20,           // landed critical swings and arrows (also inside physical_hits)
		gold_from_selling = 21,       // gold a shop paid for sales (also inside gold_gained)
		gold_spent_buying = 22,       // gold paid to shops for wares and buy-backs (also inside gold_spent)
		mail_sent = 23,               // letters sent to players
		mail_opened = 24,             // letters opened for the first time (the received count)
		map_changes = 25,             // warps onto another map (teleport tile, revive, recall)
		chat_lines = 26,              // chat lines delivered, whispers included (a count only, never the text)
		stat_points_spent = 27,       // stat points allocated
		fishing_casts = 28,           // casts that put a line in the water
		fishing_catches = 29,         // fish landed
		revives = 30,                 // revives after a death
		recalls = 31,                 // recalls to town
		crafts_succeeded = 32,        // cooking crafts that produced their output
		crafts_failed = 33,           // cooking crafts that failed their roll
		blows_dodged = 34,            // physical blows this character dodged
		blows_blocked = 35,           // physical blows this character blocked
		sessions = 36,                // world entries (lifetime only means anything; a session holds 1)
	};
	inline constexpr std::size_t statistic_slots = 37; // one past the highest id

	// Table ids (the file's "tables"): each holds [key, value] rows. Append only.
	enum class statistic_table : std::uint8_t
	{
		kills_by_creature = 1,       // key creature id (hb_world creatures.id): kills credited
		item_uses = 2,               // key item id: successful uses or consumes
		spells_cast = 3,             // key spell id: casts that resolved (mana paid)
		gathered = 4,                // key item id: units fished, mined or chopped
		crafted = 5,                 // key item id: units cooked
		seconds_on_map = 6,          // key map id (hb_world maps.id): seconds spent there; sums to seconds_played
		damage_to_creature = 7,      // key creature id: HP taken off that kind of creature
		deaths_to_creature = 8,      // key creature id: deaths whose killing blow it struck
	};
	inline constexpr std::size_t statistic_table_slots = 9; // one past the highest id

	// What the tick counts: stats by id, tables by id then key.
	struct statistics_tally
	{
		std::array<std::uint64_t, statistic_slots> stats{};
		std::array<std::unordered_map<std::uint32_t, std::uint64_t>, statistic_table_slots> tables{};
	};

	// The file's counters, sorted, keeping ids this build does not know.
	struct statistics_totals
	{
		std::map<std::uint32_t, std::uint64_t> stats;
		std::map<std::uint32_t, std::map<std::uint32_t, std::uint64_t>> tables;

		void add(const statistics_tally& tally);
		[[nodiscard]] std::uint64_t stat(statistic id) const;
		[[nodiscard]] std::uint64_t row(statistic_table table, std::uint32_t key) const;
	};

	// One session block; ended_at is 0 while it runs. Times are Unix seconds.
	struct statistics_session
	{
		std::uint64_t session_id = 0;
		std::int64_t started_at = 0;
		std::int64_t last_flush_at = 0;
		std::int64_t ended_at = 0;
		statistics_totals counters;
	};

	// One character's file.
	struct statistics_document
	{
		std::int64_t character_id = 0;
		// hb_player characters.created_at, 0 until known: a file whose value differs belongs to an earlier character
		// with the same id (a DEV database reset) and is moved aside rather than continued.
		std::int64_t character_created_at = 0;
		std::int64_t updated_at = 0;
		statistics_totals lifetime;
		std::optional<statistics_session> session; // the session in progress; null offline
		std::vector<statistics_session> recent_sessions; // closed, newest first
	};

	// worldserver.json "statistics": the one source of the statistics defaults.
	struct statistics_tuning
	{
		double flush_seconds = 60.0; // how often an online character's statistics file is rewritten
		int sessions_kept = 5;       // closed sessions each file keeps, newest first

		[[nodiscard]] bool operator==(const statistics_tuning&) const = default;
	};

	// An instant on both clocks: the wall clock stamps the file, the steady clock measures time played.
	struct statistics_time
	{
		hb::shared::util::unix_millis wall{};
		std::chrono::steady_clock::time_point steady{};

		[[nodiscard]] static statistics_time now()
		{
			return {hb::shared::util::now_unix_millis(), std::chrono::steady_clock::now()};
		}
	};

	class player_statistics_store
	{
	public:
		static constexpr int format_version = 1;
		// Under the assets root, as holiday_schedule's data folder.
		static constexpr std::string_view data_directory = "data";
		static constexpr std::string_view statistics_directory = "statistics";
		static constexpr std::string_view players_directory = "players";
		static constexpr std::string_view file_extension = ".json";
		// <id>.broken.json, then <id>.broken1.json ...: a file that would not parse, or an earlier character's.
		static constexpr std::string_view broken_suffix = ".broken";
		static constexpr int broken_names_max = 1000; // past it the move fails and the character's file is left alone
		// The scratch suffix hb::shared::config::write_text_atomic gives a file while it is written (config.cpp holds
		// the same literal); the sweep removes a gone character's leftover one.
		static constexpr std::string_view scratch_suffix = ".tmp";
		static constexpr std::string_view writer_label = "statistics";

		player_statistics_store() = default;

		// The folder (created on the writer); nothing is counted before it is opened.
		void open(const std::filesystem::path& directory);
		[[nodiscard]] bool is_open() const { return m_open; }
		[[nodiscard]] static std::filesystem::path directory_under(const std::filesystem::path& assets_dir);
		[[nodiscard]] std::filesystem::path file_of(std::int64_t character_id) const;
		// The boot sweep, on the writer, from every stored character (id -> created_at): a gone character's files are
		// deleted, one path each. An empty set while statistics files exist is taken as a bad read: nothing is deleted.
		void sweep(std::unordered_map<std::int64_t, std::int64_t> existing);

		// --- the tick ---
		// World entry: the session starts and its id is returned; the file is read on the writer, and a session a
		// crash left open is closed there first.
		std::uint64_t begin(std::int64_t character_id, std::int64_t map_id, const statistics_time& now);
		// The one counting entry point (a script API can sit on it later); an offline character counts nothing.
		void add(std::int64_t character_id, statistic stat, std::uint64_t amount = 1);
		void add(std::int64_t character_id, statistic_table table, std::int64_t key, std::uint64_t amount = 1);
		// A warp onto another map: the time so far goes to the old map.
		void map_changed(std::int64_t character_id, std::int64_t map_id, const statistics_time& now);
		// The periodic flush, when `flush_seconds` of the monotonic clock have passed.
		void step(double now_seconds, double flush_seconds, const statistics_time& now);
		// Every live character's changes to the writer now.
		void flush_all(const statistics_time& now);
		// Logout or disconnect of the session `session_id` (another session's id ends nothing): the session moves
		// into recent_sessions in one rewrite.
		void end(std::int64_t character_id, std::uint64_t session_id, const statistics_time& now);
		void end_all(const statistics_time& now);
		void set_sessions_kept(int kept) { m_sessions_kept = kept; }
		// Blocks until the writer has landed every file.
		void drain() { m_writer.drain(); }
#ifdef DEF_CLAUDE_TESTING
		[[nodiscard]] bool is_live(std::int64_t character_id) const { return m_live.contains(character_id); }
#endif

		// --- the file format (any thread) ---
		[[nodiscard]] static std::string serialize(const statistics_document& document);
		// nullopt for anything but a well-formed format-1 file.
		[[nodiscard]] static std::optional<statistics_document> parse(std::string_view text);
		// Moves `closed` to the front of recent_sessions unless its id is already there (a replayed close), then
		// drops the oldest past `kept`; true when it moved.
		static bool close_into_recent(statistics_document& document, const statistics_session& closed, int kept);

	private:
		// One online character on the tick: only what the writer has not been handed yet.
		struct live_statistics
		{
			std::uint64_t session_id = 0;
			std::int64_t started_at = 0;
			statistics_tally unflushed;
			std::int64_t map_id = 0;
			std::chrono::steady_clock::time_point accrued_until{}; // play time is counted up to here
			bool dirty = false;
		};
		// What a read of a character's file found.
		enum class file_read : std::uint8_t
		{
			missing,    // no file: a fresh statistics
			loaded,     // read and parsed
			replaced,   // broken or an earlier character's: moved aside, a fresh statistics
			unreadable, // could not be read or moved aside: counted in memory, never written
		};

		// Whole seconds since accrued_until go to seconds_played and the current map; the remainder carries.
		static void accrue(live_statistics& live, std::chrono::steady_clock::time_point now);
		static void tally_add(live_statistics& live, statistic stat, std::uint64_t amount);
		void hand_over(std::int64_t character_id, live_statistics& live, const statistics_time& now, bool closing);

		// --- the writer thread only ---
		void load_on_writer(std::int64_t character_id, int kept);
		[[nodiscard]] file_read read_on_writer(std::int64_t character_id, statistics_document& document);
		[[nodiscard]] bool move_aside_on_writer(const std::filesystem::path& file, std::int64_t character_id);
		statistics_document& document_on_writer(std::int64_t character_id, int kept);
		void write_on_writer(const statistics_document& document);
		void sweep_on_writer(const std::unordered_map<std::int64_t, std::int64_t>& existing);

		std::filesystem::path m_directory;
		bool m_open = false;
		int m_sessions_kept = statistics_tuning{}.sessions_kept;
		double m_last_flush_seconds = -1.0; // < 0: the clock starts at the first step
		std::uint64_t m_last_session_id = 0;
		std::unordered_map<std::int64_t, live_statistics> m_live;
		// Touched by writer jobs alone: the online characters' files as the writer holds them, the characters whose
		// file could not be read this session (never written), and every stored character's created_at from the sweep.
		std::unordered_map<std::int64_t, statistics_document> m_documents;
		std::unordered_set<std::int64_t> m_read_only;
		std::unordered_map<std::int64_t, std::int64_t> m_created_at;
		atomic_file_writer m_writer{std::string(writer_label)}; // last: stopped first, after the state it reads
	};

} // namespace hb::server
