#include "pivot_reload.h"

#ifdef DEF_CLAUDE_TESTING

#include "asset_archives.h"
#include "shadow.h"
#include "sprite.h"
#include "sprite_collection.h"

#include "shared/game/sprite_sheet.h"
#include "shared/util/log.h"

#include "hba/archive.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdint>
#include <exception>
#include <format>
#include <utility>

namespace hb::client
{
	namespace
	{

		using json = nlohmann::json;

		// The archive extension, and the authoring tree the default watch directory points at. The client runs
		// from <repo>/bin/client, so the source assets the Workbench edits are two levels up plus this.
		constexpr std::string_view archive_extension = ".hba";
		constexpr std::string_view stage_data_relative = "../../stage/client/data";
		constexpr std::string_view mounted_data_relative = "data";

		// An archive may be named with or without its extension ("tiles" and "tiles.hba" both mean tiles.hba).
		[[nodiscard]] std::string archive_base_name(std::string_view name)
		{
			if (name.size() > archive_extension.size() &&
			    name.substr(name.size() - archive_extension.size()) == archive_extension)
			{
				return std::string(name.substr(0, name.size() - archive_extension.size()));
			}
			return std::string(name);
		}

		// Does `entry` (empty = everything) select this path? An exact entry path, or a prefix naming a whole
		// group / folder - so "sprites/objects" reloads the group and "sprites/objects/07" reloads one sheet.
		[[nodiscard]] bool entry_selected(std::string_view selector, std::string_view path)
		{
			if (selector.empty())
			{
				return true;
			}
			if (path == selector)
			{
				return true;
			}
			return path.size() > selector.size() && path.compare(0, selector.size(), selector) == 0 &&
			       path[selector.size()] == '/';
		}

		// The frame table of one spritesheet entry, in the client's own frame type. Meta only - this reads no
		// pixels, which is what makes a whole-archive scan affordable.
		[[nodiscard]] std::vector<hb::shared::sprite_sheet::sprite_frame> read_frames(const hb::hba::entry& item)
		{
			std::vector<hb::shared::sprite_sheet::sprite_frame> frames;
			const auto& sheet = std::get<hb::hba::spritesheet_meta>(item.meta);
			frames.reserve(sheet.frames.size());
			for (const hb::hba::frame& f : sheet.frames)
			{
				hb::shared::sprite_sheet::sprite_frame frame;
				frame.x = f.x;
				frame.y = f.y;
				frame.width = f.w;
				frame.height = f.h;
				frame.pivot_x = f.pivot_x;
				frame.pivot_y = f.pivot_y;
				frames.push_back(frame);
			}
			return frames;
		}

	} // namespace

	void pivot_reload::configure(std::filesystem::path asset_root)
	{
		m_asset_root = std::move(asset_root);
	}

	std::filesystem::path pivot_reload::resolve_directory(std::string_view requested)
	{
		namespace fs = std::filesystem;
		if (!requested.empty())
		{
			m_dir = fs::path(requested);
			m_baselined = false; // a different tree: re-baseline rather than reload everything at once
			m_stamps.clear();
			return m_dir;
		}
		if (!m_dir.empty())
		{
			return m_dir;
		}
		if (m_asset_root.empty())
		{
			return {};
		}
		std::error_code ec;
		// the AUTHORING tree first - watching it is what removes the deploy step (see the header)
		const fs::path staged = fs::weakly_canonical(m_asset_root / fs::path(stage_data_relative), ec);
		if (!ec && fs::exists(staged, ec))
		{
			m_dir = staged;
			return m_dir;
		}
		// no source tree beside us (a shipped layout): fall back to the set the client actually mounted, so
		// the command still does something honest instead of failing on a path that never existed here
		m_dir = m_asset_root / fs::path(mounted_data_relative);
		return m_dir;
	}

	void pivot_reload::apply_archive(const hb::hba::archive& fresh, std::string_view archive_name,
	                                 const std::vector<pivot_reload_group>& groups, std::string_view entry,
	                                 pivot_reload_report& report)
	{
		for (const hb::hba::entry* item : fresh.entries())
		{
			if (item->type() != hb::hba::entry_type::spritesheet || !entry_selected(entry, item->path))
			{
				continue;
			}
			for (const pivot_reload_group& group : groups)
			{
				if (group.sprites == nullptr)
				{
					continue;
				}
				const std::string dir = group.prefix + "/";
				if (item->path.size() <= dir.size() || item->path.compare(0, dir.size(), dir) != 0)
				{
					continue;
				}
				const std::string_view leaf(item->path.data() + dir.size(), item->path.size() - dir.size());
				if (leaf.find('/') != std::string_view::npos)
				{
					continue; // a deeper path, not a direct "<prefix>/NN" sheet
				}
				const std::int32_t index = sprite_group_index(leaf);
				if (index < 0)
				{
					continue;
				}
				const std::size_t slot = static_cast<std::size_t>(index);
				sprite* live = group.sprites->find(slot);
				if (live == nullptr || live->is_empty())
				{
					break; // this group owns the path, but that slot is a gap / not loaded: nothing to do
				}
				++report.sheets_scanned;

				const std::vector<hb::shared::sprite_sheet::sprite_frame> fresh_frames = read_frames(*item);
				if (fresh_frames.size() != live->get_frame_count())
				{
					report.skipped.push_back({std::string(archive_name), item->path,
					                          std::format("frame count changed ({} loaded -> {} on disk) - "
					                                      "that is a sheet rebuild, not a pivot change",
					                                      live->get_frame_count(), fresh_frames.size())});
					break;
				}
				// A moved RECT means the atlas itself was repacked, so the texture on the GPU no longer
				// matches what the frame table describes. Re-uploading it is a different and much larger
				// operation; say so and leave the sheet alone rather than half-applying.
				std::size_t moved_rect = fresh_frames.size();
				for (std::size_t i = 0; i < fresh_frames.size(); ++i)
				{
					const hb::shared::sprite_sheet::sprite_frame current = live->get_frame(i);
					const hb::shared::sprite_sheet::sprite_frame& incoming = fresh_frames[i];
					if (current.x != incoming.x || current.y != incoming.y ||
					    current.width != incoming.width || current.height != incoming.height)
					{
						moved_rect = i;
						break;
					}
				}
				if (moved_rect != fresh_frames.size())
				{
					const hb::shared::sprite_sheet::sprite_frame current = live->get_frame(moved_rect);
					const hb::shared::sprite_sheet::sprite_frame& incoming = fresh_frames[moved_rect];
					report.skipped.push_back(
						{std::string(archive_name), item->path,
						 std::format("frame {} rect changed ({}x{}+{}+{} -> {}x{}+{}+{}) - the atlas moved, so "
						             "this needs a texture re-upload, not a pivot change",
						             moved_rect, current.width, current.height, current.x, current.y,
						             incoming.width, incoming.height, incoming.x, incoming.y)});
					break;
				}

				pivot_reload_report::sheet touched;
				touched.archive = std::string(archive_name);
				touched.entry = item->path;
				touched.group = group.prefix;
				touched.slot = slot;
				touched.frames = fresh_frames.size();
				for (std::size_t i = 0; i < fresh_frames.size(); ++i)
				{
					const hb::shared::sprite_sheet::sprite_frame current = live->get_frame(i);
					const hb::shared::sprite_sheet::sprite_frame& incoming = fresh_frames[i];
					if (current.pivot_x == incoming.pivot_x && current.pivot_y == incoming.pivot_y)
					{
						continue;
					}
					++touched.moved;
					if (touched.changes.size() < max_reported_changes)
					{
						touched.changes.push_back({i, current.pivot_x, current.pivot_y, incoming.pivot_x,
						                           incoming.pivot_y});
					}
				}
				if (touched.moved == 0)
				{
					break; // read, identical, nothing written - counted in sheets_scanned and no more
				}
				static_cast<void>(live->set_pivots(fresh_frames));
				if (group.shadows != nullptr && group.shadows->is_loaded())
				{
					touched.shadows_dropped = group.shadows->set_pivots(slot, fresh_frames);
				}
				report.pivots_changed += touched.moved;
				++report.sheets_changed;
				report.sheets.push_back(std::move(touched));
				break; // one group owns a given path
			}
		}
	}

	pivot_reload_report pivot_reload::reload(const std::vector<pivot_reload_group>& groups,
	                                         std::string_view archive, std::string_view entry,
	                                         std::string_view dir)
	{
		namespace fs = std::filesystem;
		pivot_reload_report report;
		const fs::path root = resolve_directory(dir);
		if (root.empty())
		{
			report.error = "no watch directory: the client has not resolved its asset root yet";
			return report;
		}
		report.dir = root.string();
		std::error_code ec;
		if (!fs::exists(root, ec))
		{
			report.error = "watch directory does not exist: " + report.dir;
			return report;
		}

		const std::string wanted = archive_base_name(archive);
		std::vector<fs::path> files;
		try
		{
			for (const fs::directory_entry& item : fs::directory_iterator(root))
			{
				// only the PRIMARY .hba of a spanned set is openable; the .hbapN sidecars are data volumes
				if (!item.is_regular_file() || item.path().extension().string() != archive_extension)
				{
					continue;
				}
				if (!wanted.empty() && item.path().stem().string() != wanted)
				{
					continue;
				}
				files.push_back(item.path());
			}
		}
		catch (const std::exception& failure)
		{
			report.error = std::string("cannot list the watch directory: ") + failure.what();
			return report;
		}
		if (files.empty())
		{
			report.error = wanted.empty()
			    ? "no .hba archives in " + report.dir
			    : "no archive '" + wanted + std::string(archive_extension) + "' in " + report.dir;
			return report;
		}

		std::sort(files.begin(), files.end());
		for (const fs::path& file : files)
		{
			try
			{
				// THE independent read: a private, short-lived mount that reads the directory only and is
				// dropped before this scope ends. It never touches the client's own mount list.
				const hb::hba::archive fresh = hb::hba::archive::mount(file);
				report.archives.push_back(file.stem().string());
				apply_archive(fresh, file.stem().string(), groups, entry, report);
			}
			catch (const std::exception& failure)
			{
				if (!report.error.empty())
				{
					report.error += "; ";
				}
				report.error += file.filename().string() + ": " + failure.what();
			}
		}
		return report;
	}

	void pivot_reload::poll(const std::vector<pivot_reload_group>& groups)
	{
		namespace fs = std::filesystem;
		const auto now = std::chrono::steady_clock::now();
		if (m_last_poll.time_since_epoch().count() != 0 && now - m_last_poll < pivot_watch_interval)
		{
			return;
		}
		m_last_poll = now;
		const fs::path root = resolve_directory({});
		if (root.empty())
		{
			return;
		}

		std::vector<std::pair<std::string, stamp>> current;
		try
		{
			for (const fs::directory_entry& item : fs::directory_iterator(root))
			{
				if (!item.is_regular_file() || item.path().extension().string() != archive_extension)
				{
					continue;
				}
				current.push_back({item.path().stem().string(),
				                   stamp{item.last_write_time(), item.file_size()}});
			}
		}
		catch (const std::exception&)
		{
			return; // the tree is not there (or is mid-swap): look again next interval
		}

		if (!m_baselined)
		{
			// First look: remember what is on disk without reloading any of it. Starting the client is not
			// an edit, and treating it as one would re-apply every pivot in the tree on the first frame.
			m_stamps.clear();
			for (auto& [name, mark] : current)
			{
				m_stamps.insert({name, mark});
			}
			m_baselined = true;
			return;
		}

		for (const auto& [name, mark] : current)
		{
			const auto known = m_stamps.find(name);
			if (known != m_stamps.end() && known->second.written == mark.written &&
			    known->second.size == mark.size)
			{
				continue;
			}
			const pivot_reload_report report = reload(groups, name, {}, {});
			if (!report.error.empty())
			{
				// A save still landing reads as a failed open. Leave the baseline alone so the next poll
				// retries this file rather than declaring it seen.
				log::warning("pivot watch: {}.hba not readable yet ({})", name, report.error);
				continue;
			}
			if (known == m_stamps.end())
			{
				m_stamps.insert({name, mark});
			}
			else
			{
				known->second = mark;
			}
			if (report.sheets_changed != 0)
			{
				log::info("pivot watch: {}.hba - {} pivot(s) moved across {} sheet(s)", name,
				          report.pivots_changed, report.sheets_changed);
			}
			for (const pivot_reload_report::skip& item : report.skipped)
			{
				log::warning("pivot watch: skipped {} - {}", item.entry, item.reason);
			}
		}
	}

	std::string pivot_reload_json(const pivot_reload_report& report)
	{
		json out;
		out["dir"] = report.dir;
		out["archives"] = report.archives;
		out["sheets_scanned"] = report.sheets_scanned;
		out["sheets_changed"] = report.sheets_changed;
		out["pivots_changed"] = report.pivots_changed;
		out["sheets"] = json::array();
		for (const pivot_reload_report::sheet& item : report.sheets)
		{
			json sheet;
			sheet["archive"] = item.archive;
			sheet["entry"] = item.entry;
			sheet["group"] = item.group;
			sheet["slot"] = item.slot;
			sheet["frames"] = item.frames;
			sheet["moved"] = item.moved;
			sheet["shadows_dropped"] = item.shadows_dropped;
			sheet["changes"] = json::array();
			for (const pivot_reload_report::change& moved : item.changes)
			{
				sheet["changes"].push_back(json{{"frame", moved.frame},
				                                {"from", json::array({moved.from_x, moved.from_y})},
				                                {"to", json::array({moved.to_x, moved.to_y})}});
			}
			if (item.changes.size() < item.moved)
			{
				sheet["changes_omitted"] = item.moved - item.changes.size();
			}
			out["sheets"].push_back(std::move(sheet));
		}
		out["skipped"] = json::array();
		for (const pivot_reload_report::skip& item : report.skipped)
		{
			out["skipped"].push_back(
				json{{"archive", item.archive}, {"entry", item.entry}, {"reason", item.reason}});
		}
		if (!report.error.empty())
		{
			out["read_error"] = report.error;
		}
		return out.dump();
	}

} // namespace hb::client

#endif // DEF_CLAUDE_TESTING
