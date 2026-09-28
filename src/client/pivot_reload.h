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

	// LIVE PIVOT RELOAD - debug/testing builds only (DEF_CLAUDE_TESTING).
	//
	// Re-reads the per-frame PIVOTS of already-loaded sprite sheets from a .hba on disk and writes them
	// into the live sheets in place, so an anchor authored in the HBA Workbench shows up in the running
	// client without a restart. Pivots are the whole of what moves: the renderer blits at
	// dest = anchor + pivot (sprite::draw_tinted), so those two int16s per frame ARE where the art sits.
	// Pixels, atlas rects and the uploaded texture are never touched.
	//
	// The loop this exists to collapse is: edit -> save -> deploy -> restart -> walk back to the object.
	// It becomes: edit -> save.
	//
	// TWO THINGS IT DELIBERATELY DOES NOT DO
	//
	// 1. It never RE-MOUNTS the client's archive set. asset_archives builds its mount list once, in its
	//    constructor, and every sprite_sheet_slot holds a NON-OWNING pointer into it (asset_archives.h) -
	//    so re-mounting would dangle every loaded sheet. Each reload instead opens the file
	//    INDEPENDENTLY, with its own short-lived hb::hba::archive::mount, reads the directory (which is
	//    where the frame table lives, so this costs no pixel read at all) and drops it again before
	//    returning. That is safe alongside the client's own mount because hb::hba keeps NO persistent file
	//    handle: mount() and materialize() each open a local std::ifstream and let it close on return
	//    (hba-lib, projects/hba/src/archive.cpp:1016 and :1285). Nothing here holds a handle across a
	//    frame, so a Workbench save can always replace the file.
	// 2. It never applies a sheet whose GEOMETRY moved. A changed frame count, or a changed atlas rect,
	//    means the sheet's pixels were repacked and the texture already on the GPU no longer matches -
	//    that is a re-upload, not a pivot poke. Such a sheet is SKIPPED and reported as skipped, never
	//    half-applied.
	//
	// WHICH FILE IS READ, AND THE DIVERGENCE THAT CREATES
	//
	// The default watch directory is the AUTHORING tree (<asset_root>/../../stage/client/data), NOT the
	// deployed set the client actually mounted (<asset_root>/data). That is the entire point - watching
	// stage/ is what takes the deploy step out of the loop. The consequence, which will confuse somebody
	// eventually, is that after a reload the client's PIVOTS come from stage/ while its PIXELS still come
	// from bin/. That is acceptable precisely because the geometry check above guarantees the two agree on
	// every rect, and it disappears the moment the change is deployed normally. It is also why this is
	// debug-only. The directory is not hardcoded to that layout: any call may name its own `dir`, and the
	// one it names is remembered for the watcher too.

	// One live, reloadable sprite group: the archive prefix its sheets were loaded from
	// ("sprites/objects") and the loaded art, addressed by that group's slot index.
	//
	// Handed in FRESH on every call. The reloader keeps no pointer to a sprite, a collection or an archive
	// between calls, so nothing here outlives the call it was collected for - which is what stops a
	// collection that has since been cleared or re-loaded from being written through a stale pointer.
	struct pivot_reload_group
	{
		std::string prefix;
		sprite_collection* sprites = nullptr;
		// Optional DERIVED art keyed by the same (sheet, frame) - its bakes are measured in anchor space,
		// so they are re-pointed and dropped together with the pivots they were built around. Null when the
		// group has none.
		shadow_caster* shadows = nullptr;
	};

	// What one reload did. The bridge serializes this verbatim, so a caller can tell a no-op from a real
	// reload without guessing.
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

	// The report as a JSON object (as text). Lives here rather than in the bridge so the watcher and the
	// bridge command describe a reload identically.
	[[nodiscard]] std::string pivot_reload_json(const pivot_reload_report& report);

	// How often the watcher looks at the tree. Half a second is below the "did that do anything?"
	// threshold while an author tabs between the Workbench and the client, and the scan is a handful of
	// directory stats, so it never registers against a frame.
	inline constexpr std::chrono::milliseconds pivot_watch_interval{500};

	// At most this many individual pivot moves are listed per sheet; the rest are still counted. A sheet
	// that was re-authored wholesale would otherwise hand the bridge a reply thousands of rows long.
	inline constexpr std::size_t max_reported_changes = 32;

	class pivot_reload
	{
	public:
		// The asset root the default watch directory is derived from (the client's own runtime root, i.e.
		// bin/client). Until this is called every reload is a no-op with an explanatory error, because
		// nothing can say which tree "stage" means.
		void configure(std::filesystem::path asset_root);

		// THE reload, and the only implementation of one. `archive` empty = every .hba in the directory
		// (a bare name or a file name both work: "tiles" and "tiles.hba"). `entry` empty = every sheet;
		// otherwise an exact entry path ("sprites/objects/07") or a group prefix ("sprites/objects").
		// `dir` empty = the remembered directory, else that directory, remembered from here on.
		[[nodiscard]] pivot_reload_report reload(const std::vector<pivot_reload_group>& groups,
		                                         std::string_view archive, std::string_view entry,
		                                         std::string_view dir);

		// The convenience trigger: a cheap mtime poll on its own timer, NOT per-frame work and not a thread.
		// It calls reload() above - it is a trigger, never a second mechanism. The first call BASELINES the
		// tree (so starting the client is not itself a change); afterwards an archive whose write time or
		// size moved is reloaded on its own. An archive that fails to open keeps its old baseline, so a save
		// still landing is simply retried on the next poll.
		void poll(const std::vector<pivot_reload_group>& groups);

	private:
		// What the watcher remembers per file. Size is carried alongside the write time because a
		// same-second save that changes the content is exactly what an authoring loop produces.
		struct stamp
		{
			std::filesystem::file_time_type written{};
			std::uintmax_t size = 0;
		};

		// The directory a call operates on: `requested` when it names one (and it becomes the remembered
		// one), else the remembered one, else the default probe - the authoring tree if it is there, the
		// mounted set beside the exe otherwise. Empty when configure() has not run.
		[[nodiscard]] std::filesystem::path resolve_directory(std::string_view requested);

		// Reads one TEMPORARILY mounted archive and applies what it can to `groups`, appending to `report`.
		// `fresh` is the independent mount described at the top of this file, never the client's own.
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
