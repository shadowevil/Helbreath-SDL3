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
#include <future>
#include <format>
#include <utility>

namespace hb::client
{
	std::string pivot_reload::archive_base_name(std::string_view name)
	{
		if (name.size() > archive_file_extension.size() &&
		    name.substr(name.size() - archive_file_extension.size()) == archive_file_extension)
		{
			return std::string(name.substr(0, name.size() - archive_file_extension.size()));
		}
		return std::string(name);
	}

	bool pivot_reload::entry_selected(std::string_view selector, std::string_view path)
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

	std::int32_t pivot_reload::named_sheet_index(std::string_view path, const pivot_reload_group& group)
	{
		const std::string group_dir = group.prefix + "/";
		if (!path.starts_with(group_dir))
		{
			return not_owned;
		}
		const std::string_view name = path.substr(group_dir.size());
		for (std::size_t i = 0; i < group.sheet_names.size(); ++i)
		{
			if (group.sheet_names[i] == name)
			{
				return static_cast<std::int32_t>(i);
			}
		}
		return not_owned;
	}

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
		// the AUTHORING tree first - watching it is what removes the deploy step
		const fs::path staged = fs::weakly_canonical(m_asset_root / fs::path(stage_data_relative), ec);
		if (!ec && fs::exists(staged, ec))
		{
			m_dir = staged;
			return m_dir;
		}
		// no source tree beside us (a shipped layout): fall back to the set the client actually mounted
		m_dir = m_asset_root / fs::path(mounted_data_relative);
		return m_dir;
	}

	std::vector<pivot_reload::fresh_sheet> pivot_reload::read_sheets(const hb::hba::archive& fresh,
	                                                                  std::string_view entry)
	{
		std::vector<fresh_sheet> sheets;
		for (const hb::hba::entry* item : fresh.entries())
		{
			if (item->type() == hb::hba::entry_type::spritesheet && entry_selected(entry, item->path))
			{
				sheets.push_back({item->path, sheet_frames(std::get<hb::hba::spritesheet_meta>(item->meta))});
			}
		}
		return sheets;
	}

	void pivot_reload::apply_archive(const hb::hba::archive& fresh, std::string_view archive_name,
	                                 const std::vector<pivot_reload_group>& groups, std::string_view entry,
	                                 pivot_reload_report& report)
	{
		apply_sheets(read_sheets(fresh, entry), archive_name, groups, report, first_sheet,
		             std::chrono::steady_clock::time_point::max());
	}

	std::size_t pivot_reload::apply_sheets(const std::vector<fresh_sheet>& sheets, std::string_view archive_name,
	                                       const std::vector<pivot_reload_group>& groups,
	                                       pivot_reload_report& report, std::size_t first,
	                                       std::chrono::steady_clock::time_point deadline)
	{
		std::size_t next = first;
		for (; next < sheets.size(); ++next)
		{
			if (std::chrono::steady_clock::now() >= deadline)
			{
				return next; // out of budget: the caller resumes here on its next call
			}
			const fresh_sheet& item_sheet = sheets[next];
			for (const pivot_reload_group& group : groups)
			{
				if (group.sprites == nullptr)
				{
					continue;
				}
				const std::int32_t index = group.sheet_names.empty()
				                               ? sprite_group_entry_index(item_sheet.path, group.prefix + "/")
				                               : named_sheet_index(item_sheet.path, group);
				if (index < 0)
				{
					continue;
				}
				const std::size_t slot = group.first_slot + static_cast<std::size_t>(index);
				sprite* live = group.sprites->find(slot);
				if (live == nullptr || live->is_empty())
				{
					break; // this group owns the path, but that slot is a gap / not loaded: nothing to do
				}
				++report.sheets_scanned;

				const std::vector<hb::shared::sprite_sheet::sprite_frame>& fresh_frames = item_sheet.frames;
				if (fresh_frames.size() != live->get_frame_count())
				{
					report.skipped.push_back({std::string(archive_name), item_sheet.path,
					                          std::format("frame count changed ({} loaded -> {} on disk) - "
					                                      "that is a sheet rebuild, not a pivot change",
					                                      live->get_frame_count(), fresh_frames.size())});
					break;
				}
				// a moved RECT means the atlas was repacked: a texture re-upload, never half-applied here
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
						{std::string(archive_name), item_sheet.path,
						 std::format("frame {} rect changed ({}x{}+{}+{} -> {}x{}+{}+{}) - the atlas moved, so "
						             "this needs a texture re-upload, not a pivot change",
						             moved_rect, current.width, current.height, current.x, current.y,
						             incoming.width, incoming.height, incoming.x, incoming.y)});
					break;
				}

				pivot_reload_report::sheet touched;
				touched.archive = std::string(archive_name);
				touched.entry = item_sheet.path;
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
		return next;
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
				if (!item.is_regular_file() || item.path().extension().string() != archive_file_extension)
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
			    : "no archive '" + wanted + std::string(archive_file_extension) + "' in " + report.dir;
			return report;
		}

		std::sort(files.begin(), files.end());
		for (const fs::path& file : files)
		{
			try
			{
				// THE independent read: a private, short-lived, directory-only mount, never the client's own
				const hb::hba::archive fresh = hb::hba::archive::mount(file, asset_archives::mount_key());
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

	pivot_reload::mount_result pivot_reload::mount_archive(const std::filesystem::path& file)
	{
		mount_result out;
		try
		{
			// THE independent read: a private, short-lived, directory-only mount, never the client's own; closed here,
			// so the file is free for the next save the moment the frames are copied out
			const hb::hba::archive fresh = hb::hba::archive::mount(file, asset_archives::mount_key());
			out.sheets = read_sheets(fresh, {});
		}
		catch (const std::exception& failure)
		{
			out.error = file.filename().string() + ": " + failure.what();
		}
		return out;
	}

	bool pivot_reload::advance_job(const std::function<std::vector<pivot_reload_group>()>& make_groups)
	{
		if (!m_job.has_value())
		{
			return false;
		}
		mount_job& job = *m_job;
		if (!job.mounted.has_value())
		{
			if (job.result.wait_for(no_wait) != std::future_status::ready)
			{
				return true; // the worker is still reading the archive
			}
			job.mounted = job.result.get(); // the hand-over: the worker is finished with it, only this thread reads it
			if (!job.mounted->error.empty())
			{
				// a save still landing reads as a failed open: keep the old baseline, so it is retried once it settles
				log::warning("pivot watch: {}.hba not readable yet ({})", job.name, job.mounted->error);
				m_job.reset();
				return false;
			}
		}
		if (!job.groups.has_value())
		{
			job.groups = make_groups(); // once per job: the slices share it
		}
		const auto deadline = std::chrono::steady_clock::now() + pivot_apply_budget;
		job.cursor = apply_sheets(job.mounted->sheets, job.name, *job.groups, job.report, job.cursor, deadline);
		if (job.cursor < job.mounted->sheets.size())
		{
			return true; // out of budget: the rest is applied on the next calls
		}
		m_stamps[job.name] = job.mark;
		if (job.report.sheets_changed != 0)
		{
			log::info("pivot watch: {}.hba - {} pivot(s) moved across {} sheet(s)", job.name,
			          job.report.pivots_changed, job.report.sheets_changed);
		}
		for (const pivot_reload_report::skip& item : job.report.skipped)
		{
			log::warning("pivot watch: skipped {} - {}", item.entry, item.reason);
		}
		m_job.reset();
		return false;
	}

	void pivot_reload::poll(const std::function<std::vector<pivot_reload_group>()>& make_groups)
	{
		namespace fs = std::filesystem;
		if (advance_job(make_groups))
		{
			return; // one archive at a time: the directory is looked at again once this one is done
		}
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
		std::vector<std::pair<std::string, fs::path>> paths;
		try
		{
			for (const fs::directory_entry& item : fs::directory_iterator(root))
			{
				if (!item.is_regular_file() || item.path().extension().string() != archive_file_extension)
				{
					continue;
				}
				current.push_back({item.path().stem().string(),
				                   stamp{item.last_write_time(), item.file_size()}});
				paths.push_back({item.path().stem().string(), item.path()});
			}
		}
		catch (const std::exception&)
		{
			return; // the tree is not there (or is mid-swap): look again next interval
		}

		if (!m_baselined)
		{
			// first look: baseline without reloading - starting the client is not an edit
			m_stamps.clear();
			for (auto& [name, mark] : current)
			{
				m_stamps.insert({name, mark});
			}
			m_baselined = true;
			return;
		}

		// an archive that has gone from the folder has nothing left to wait for
		std::erase_if(m_pending, [&](const auto& waiting)
		{
			return std::none_of(current.begin(), current.end(),
			                    [&](const auto& listed)
			                    {
				                    return listed.first == waiting.first;
			                    });
		});

		for (const auto& [name, mark] : current)
		{
			const auto known = m_stamps.find(name);
			if (known != m_stamps.end() && known->second.written == mark.written &&
			    known->second.size == mark.size)
			{
				m_pending.erase(name);
				continue;
			}
			// a changed stamp starts (or, if it moved again, restarts) the settle wait
			pending_change& wait = m_pending[name];
			if (wait.since.time_since_epoch().count() == 0 || wait.seen.written != mark.written ||
			    wait.seen.size != mark.size)
			{
				wait.seen = mark;
				wait.since = now;
				continue;
			}
			if (now - wait.since < pivot_settle_interval)
			{
				continue;
			}
			if (known == m_stamps.end())
			{
				m_stamps.insert({name, mark}); // a new file: baselined, nothing of it is mounted yet
				m_pending.erase(name);
				continue;
			}
			const auto path = std::find_if(paths.begin(), paths.end(), [&](const auto& entry)
			{
				return entry.first == name;
			});
			m_job = mount_job{name, mark, std::async(std::launch::async, mount_archive, path->second)};
			m_pending.erase(name);
			return;
		}
	}

	std::string pivot_reload_json(const pivot_reload_report& report)
	{
		using json = nlohmann::json;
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
