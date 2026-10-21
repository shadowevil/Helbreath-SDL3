#pragma once

#include "shared/util/claude_testing.h"

#ifdef DEF_CLAUDE_TESTING

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <future>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "shared/game/sprite_sheet.h"

namespace hb::hba
{
	class archive;
}

namespace hb::client
{

	class shadow_caster;
	class sprite_collection;

	// LIVE PIVOT RELOAD (testing builds): re-reads frame PIVOTS from a .hba on disk into the live sheets, so
	// an anchor authored in the Workbench shows without a restart. Pixels, rects and textures never change.

	// One reloadable sprite group ("sprites/objects") and its loaded art, handed in FRESH on every call so no
	// pointer outlives it.
	struct pivot_reload_group
	{
		std::string prefix;
		sprite_collection* sprites = nullptr;
		shadow_caster* shadows = nullptr; // optional derived art, re-pointed with its pivots; null when none
		// a group of NAMED sheets (HB-0458): "<prefix>/<sheet_names[i]>" is slot i; empty = numbered "<prefix>/NN"
		std::vector<std::string_view> sheet_names;
		// the collection slot of the group's first sheet (HB-0546): a family sheet "sprites/ui/<family>/00" is loaded
		// into a slot past the other groups' sheets, and the sheet number is added to this to find it
		std::size_t first_slot = 0;
	};

	// What one reload did, serialized verbatim by the bridge so a no-op is distinguishable from a reload.
	struct pivot_reload_report
	{
		// One pivot that actually moved.
		struct change
		{
			std::size_t frame = 0;
			std::int16_t from_x = 0;
			std::int16_t from_y = 0;
			std::int16_t to_x = 0;
			std::int16_t to_y = 0;
		};

		// One sheet whose pivots were applied (sheets with nothing to change are counted, not listed).
		struct sheet
		{
			std::string archive;
			std::string entry;
			std::string group;
			std::size_t slot = 0;
			std::size_t frames = 0;
			std::size_t moved = 0;
			bool shadows_dropped = false;
			std::vector<change> changes; // capped at max_reported_changes
		};

		// One sheet that was NOT applied, and why. Never silent: a skip is the interesting outcome.
		struct skip
		{
			std::string archive;
			std::string entry;
			std::string reason;
		};

		std::string dir;
		std::vector<std::string> archives; // the archive files actually read
		std::vector<sheet> sheets;
		std::vector<skip> skipped;
		std::size_t sheets_scanned = 0;
		std::size_t sheets_changed = 0;
		std::size_t pivots_changed = 0;
		std::string error; // non-empty when a file could not be read at all
	};

	// The report as JSON text, shared so the watcher and the bridge command describe a reload identically.
	[[nodiscard]] std::string pivot_reload_json(const pivot_reload_report& report);

	class pivot_reload
	{
	public:
		// The runtime root (bin/client) the default watch directory derives from; until set, a reload is a
		// no-op with an explanatory error.
		void configure(std::filesystem::path asset_root);

		// THE reload. Empty `archive` = every .hba ("tiles" or "tiles.hba"); empty `entry` = every sheet, else
		// an exact path or group prefix; empty `dir` = the remembered directory, else that one, remembered.
		[[nodiscard]] pivot_reload_report reload(const std::vector<pivot_reload_group>& groups,
		                                         std::string_view archive, std::string_view entry,
		                                         std::string_view dir);

		// A cheap mtime/size poll on its own timer - a trigger, never a second mechanism. The first call baselines
		// the tree. A changed archive is left alone until its stamp has held still for pivot_settle_interval (an
		// authoring tool rewriting it every few seconds is mid-write), then mounted on a worker thread; only the
		// pivot comparison runs here. `make_groups` is called only when a mounted archive is ready to apply, so
		// the frames between polls build nothing. A file that fails to open is retried after it settles again.
		void poll(const std::function<std::vector<pivot_reload_group>()>& make_groups);

	private:
		// The source assets the Workbench edits, from the client's <repo>/bin/client root.
		static constexpr std::string_view stage_data_relative = "../../stage/client/data";
		static constexpr std::string_view mounted_data_relative = "data";
		// Half a second sits below the "did that do anything?" threshold; the scan is a few directory stats.
		static constexpr std::chrono::milliseconds pivot_watch_interval{500};
		// Pivot moves listed per sheet (the rest are counted), so a wholesale re-author stays a short reply.
		static constexpr std::size_t max_reported_changes = 32;

		// Size rides with the write time: a same-second save is exactly what an authoring loop produces.
		struct stamp
		{
			std::filesystem::file_time_type written{};
			std::uintmax_t size = 0;
		};

		// `requested` (then remembered), else the remembered one, else the authoring tree if present, else the
		// mounted set beside the exe. Empty when configure() has not run.
		[[nodiscard]] std::filesystem::path resolve_directory(std::string_view requested);

		// An archive named with or without its extension ("tiles" and "tiles.hba" both mean tiles.hba).
		[[nodiscard]] static std::string archive_base_name(std::string_view name);
		// Does `selector` (empty = everything) pick this path - exactly, or as a group / folder prefix?
		[[nodiscard]] static bool entry_selected(std::string_view selector, std::string_view path);
		// A named group's slot for `path` ("<prefix>/<name>" -> the name's index), or not_owned.
		static constexpr std::int32_t not_owned = -1; // matches sprite_group_entry_index's "not this group"
		[[nodiscard]] static std::int32_t named_sheet_index(std::string_view path, const pivot_reload_group& group);

		// One sprite sheet's frames as the fresh archive holds them: plain data, so the mount can be closed before
		// anything is applied.
		struct fresh_sheet
		{
			std::string path;
			std::vector<hb::shared::sprite_sheet::sprite_frame> frames;
		};

		// The selected spritesheet entries of one temporarily mounted archive (`fresh` is an independent mount, never
		// the client's own: re-mounting that would dangle every loaded sheet). Pure; safe on a worker thread.
		[[nodiscard]] static std::vector<fresh_sheet> read_sheets(const hb::hba::archive& fresh, std::string_view entry);

		// Applies read_sheets() of one archive to `groups`, all at once (the synchronous reload).
		static void apply_archive(const hb::hba::archive& fresh, std::string_view archive_name,
		                          const std::vector<pivot_reload_group>& groups, std::string_view entry,
		                          pivot_reload_report& report);

		// Applies `sheets` from index `first`, one whole sheet at a time (a sheet is never half-applied), stopping
		// at `deadline`; returns the index to resume from (the sheet count when done).
		static std::size_t apply_sheets(const std::vector<fresh_sheet>& sheets, std::string_view archive_name,
		                                const std::vector<pivot_reload_group>& groups, pivot_reload_report& report,
		                                std::size_t first, std::chrono::steady_clock::time_point deadline);

		// A changed archive waiting for its stamp to hold still.
		struct pending_change
		{
			stamp seen;
			std::chrono::steady_clock::time_point since{};
		};

		// One archive read off the main thread: its sheets (the mount is already closed), or why it could not be read.
		struct mount_result
		{
			std::vector<fresh_sheet> sheets;
			std::string error;
		};

		// The one mount in flight, then its sliced apply.
		struct mount_job
		{
			std::string name;
			stamp mark;
			std::future<mount_result> result;
			std::optional<mount_result> mounted; // set once the worker is done; read on the main thread only
			std::optional<std::vector<pivot_reload_group>> groups; // built when the first slice runs, then reused
			std::size_t cursor = 0;              // the next sheet to apply
			pivot_reload_report report;
		};

		// The main-thread time one call may spend applying a mounted archive: the rest waits for the next call.
		static constexpr std::chrono::microseconds pivot_apply_budget{1000};

		// a zero-length wait: a future's ready check that never blocks
		static constexpr std::chrono::seconds no_wait{0};
		// where a whole-archive apply starts
		static constexpr std::size_t first_sheet = 0;

		// A changed archive must hold the same stamp this long before it is read: a save in progress is not an edit.
		static constexpr std::chrono::milliseconds pivot_settle_interval{1500};

		// Mounts `file` on the worker; never throws (the failure rides in the result).
		[[nodiscard]] static mount_result mount_archive(const std::filesystem::path& file);
		// Applies the next slice of a finished mount to the live sheets; at the end logs what moved and records the
		// stamp as the baseline. Returns true while the job still has work.
		bool advance_job(const std::function<std::vector<pivot_reload_group>()>& make_groups);

		std::filesystem::path m_asset_root;
		std::filesystem::path m_dir; // resolved once, then remembered (an explicit `dir` replaces it)
		std::unordered_map<std::string, stamp> m_stamps;
		std::unordered_map<std::string, pending_change> m_pending;
		std::optional<mount_job> m_job;
		bool m_baselined = false;
		std::chrono::steady_clock::time_point m_last_poll{};
	};

} // namespace hb::client

#endif // DEF_CLAUDE_TESTING
