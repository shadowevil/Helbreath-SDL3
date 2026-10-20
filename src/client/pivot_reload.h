#pragma once

#include "shared/util/claude_testing.h"

#ifdef DEF_CLAUDE_TESTING

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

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

		// A cheap mtime/size poll on its own timer that calls reload() - a trigger, never a second mechanism.
		// The first call baselines the tree; a file that fails to open is retried next poll.
		void poll(const std::vector<pivot_reload_group>& groups);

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

		// Applies one temporarily mounted archive to `groups`. `fresh` is an independent mount, never the
		// client's own (re-mounting that would dangle every loaded sheet).
		static void apply_archive(const hb::hba::archive& fresh, std::string_view archive_name,
		                          const std::vector<pivot_reload_group>& groups, std::string_view entry,
		                          pivot_reload_report& report);

		std::filesystem::path m_asset_root;
		std::filesystem::path m_dir; // resolved once, then remembered (an explicit `dir` replaces it)
		std::unordered_map<std::string, stamp> m_stamps;
		bool m_baselined = false;
		std::chrono::steady_clock::time_point m_last_poll{};
	};

} // namespace hb::client

#endif // DEF_CLAUDE_TESTING
