#include "world_runtime.h"

#include "shared/util/log.h"
#include "shared/util/self_test.h"

#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

// HB-0582: the DEV test spawns file's self-test.
namespace hb::server
{

#ifdef DEF_CLAUDE_TESTING
	bool world_runtime::self_test_test_spawns(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;
		constexpr std::string_view test_map = "default";
		constexpr int test_wander = 3;
		constexpr int good_x = 138;
		constexpr int good_y = 37;
		constexpr int off_map = -5;

		// Any template does: the file names it by internal_name, as the dev file does.
		creature_service plain;
		check(plain.load(world) && !plain.templates().empty(), "test spawns: the verify world loads its creatures");
		if (!check.ok())
		{
			return false;
		}
		const std::string creature_name = plain.templates().begin()->second.internal_name;

		// The fixture lives in the repo's server scratch (working/.claude-working/server), found above the run folder.
		std::filesystem::path scratch;
		std::error_code probe;
		for (std::filesystem::path at = std::filesystem::current_path(probe); !at.empty(); at = at.parent_path())
		{
			if (std::filesystem::is_directory(at / "working" / ".claude-working", probe))
			{
				scratch = at / "working" / ".claude-working" / "server";
				break;
			}
			if (at == at.parent_path())
			{
				break;
			}
		}
		if (!scratch.empty())
		{
			std::filesystem::create_directories(scratch, probe);
		}
		if (scratch.empty() || probe)
		{
			log::info("self-test skip: the test spawns test found no working/.claude-working above '{}'",
			          std::filesystem::current_path(probe).string());
			return true;
		}

		// Seven entries: two usable, an unknown creature, an unknown map, a bad facing, a point off its map and a rect
		// off its map.
		const std::filesystem::path file = scratch / std::format("self_test_test_spawns_{}.json", world.schema_name());
		// Removed on every way out, a failed check included.
		struct remove_on_exit
		{
			const std::filesystem::path& path;
			~remove_on_exit()
			{
				std::error_code ignored;
				std::filesystem::remove(path, ignored);
			}
		} cleanup{file};
		const auto write_file = [&file](const std::string& text)
		{
			std::ofstream out(file, std::ios::binary | std::ios::trunc);
			out << text;
		};
		const auto entry = [](std::string_view creature, std::string_view map, int x, int y, std::string_view extra)
		{
			return std::format(R"({{"creature": "{}", "map": "{}", "point": [{}, {}], "spawn_limit": 1, )"
			                   R"("respawn_delay_ms": 1000{}}})",
			                   creature, map, x, y, extra);
		};
		const std::string body = std::format(
			"// a comment, as the dev file carries\n{{\"spawns\": [{}, {}, {}, {}, {}, {}, {}]}}",
			entry(creature_name, test_map, good_x, good_y, ", \"facing\": 4, \"wander\": 0"),
			entry(creature_name, test_map, good_x, good_y, std::format(", \"wander\": {}", test_wander)),
			entry("no_such_creature_hb0582", test_map, good_x, good_y, ""),
			entry(creature_name, "no_such_map_hb0582", good_x, good_y, ""),
			entry(creature_name, test_map, good_x, good_y, ", \"facing\": 9"),
			entry(creature_name, test_map, off_map, off_map, ""),
			entry(creature_name, test_map, good_x, good_y,
			      std::format(", \"rect\": {{\"x\": {}, \"y\": {}, \"w\": 5, \"h\": 5}}", off_map, off_map)));
		write_file(body);

		const test_spawns_file test_spawns = file;
		const auto test_spawns_of = [](const creature_service& creatures)
		{
			std::vector<creature_spawn_def> found;
			for (const creature_spawn_def& spawn : creatures.spawns())
			{
				if (spawn.from_test_file)
				{
					found.push_back(spawn);
				}
			}
			return found;
		};

		creature_service with_file;
		const bool loaded = with_file.load(world, test_spawns);
		const std::size_t before_screen = test_spawns_of(with_file).size();
		with_file.screen_test_spawns(maps);
		const std::vector<creature_spawn_def> kept = test_spawns_of(with_file);
		check(loaded && before_screen == 4 && kept.size() == 2,
		      "test spawns: an unknown creature, an unknown map and a bad facing are skipped; an off-map point and "
		      "rect are screened out against the booted maps");
		check(kept.size() == 2 && kept[0].id < 0 && kept[1].id < 0 && kept[0].id != kept[1].id &&
		          kept[0].wander_radius == 0 && kept[1].wander_radius == test_wander && kept[0].facing == 4,
		      "test spawns: each kept entry has its own negative id, its facing and its wander override");
		check(with_file.spawns().size() == plain.spawns().size() + kept.size(),
		      "test spawns: the creature_spawns rows load beside them, unchanged");

		// An instance takes the override over the template's wander_distance, and is never stored.
		if (kept.size() == 2)
		{
			const creature_template* tmpl = with_file.template_of(kept[1].creature_id);
			npc wanderer;
			if (tmpl != nullptr)
			{
				init_npc_from_template(wanderer, *tmpl, kept[1], 0);
			}
			check(tmpl != nullptr && wanderer.wander_radius == test_wander && wanderer.test_spawn &&
			          !wanderer.is_persisted(),
			      "test spawns: an instance wanders by the entry's radius and has no spawned_creatures row");
		}

		// The reload sees an edit: the creatures fingerprint moves with the file's text, and no file is the plain one.
		const std::optional<std::uint64_t> first = content_reload::fingerprint(world, content_group::creatures, test_spawns);
		write_file(body + "\n");
		const std::optional<std::uint64_t> edited = content_reload::fingerprint(world, content_group::creatures, test_spawns);
		const std::optional<std::uint64_t> none = content_reload::fingerprint(world, content_group::creatures);
		check(first.has_value() && edited.has_value() && first != edited && none != edited,
		      "test spawns: an edit to the file moves the creatures fingerprint, so /reload re-reads it");

		// A manual reload after an edit: the check finds the creatures group moved and builds it with the new entry.
		content_fingerprints serving{};
		for (const content_group group : all_content_groups)
		{
			serving[content_group_index(group)] = content_reload::fingerprint(world, group, test_spawns);
		}
		const std::string rewandered = std::format(
			"{{\"spawns\": [{}]}}", entry(creature_name, test_map, good_x, good_y, ", \"wander\": 4"));
		write_file(rewandered);
		const content_build reload = content_reload::build(world, serving, test_spawns);
		const content_build::group_state& creatures_state =
			reload.groups[content_group_index(content_group::creatures)];
		std::optional<int> reloaded_wander;
		if (reload.creatures.has_value())
		{
			for (const creature_spawn_def& spawn : reload.creatures->spawns())
			{
				if (spawn.from_test_file)
				{
					reloaded_wander = spawn.wander_radius;
				}
			}
		}
		check(reload.trusted && creatures_state.changed && creatures_state.failure.empty() && reloaded_wander == 4,
		      "test spawns: a manual reload after a file edit reloads the creatures group with the new entry");

		// A live reload on a running world: the swap retires the test creature, and its spawn brings it back once its
		// respawn delay runs out (a retired live creature frees its spawn's slot).
		{
			constexpr double start = 1000.0;
			self_test_rig rig(world, maps);
			check(rig.loaded, "test spawns: the runtime rig loads");
			write_file(std::format("{{\"spawns\": [{}]}}", entry(creature_name, test_map, good_x, good_y, "")));
			const bool rig_loaded = rig.loaded && rig.creatures.load(world, test_spawns);
			rig.creatures.screen_test_spawns(maps);
			const creature_spawn_def* spawn = nullptr;
			for (const creature_spawn_def& candidate : rig.creatures.spawns())
			{
				if (candidate.from_test_file)
				{
					spawn = &candidate;
				}
			}
			const game::map_data* map = spawn != nullptr ? maps.map_of(spawn->map_id) : nullptr;
			check(rig_loaded && spawn != nullptr && map != nullptr, "test spawns: the rig serves one test spawn");
			if (rig_loaded && spawn != nullptr && map != nullptr)
			{
				world_runtime& sim = *rig.sim;
				const int spawn_id = spawn->id;
				sim.m_now_seconds = start;
				const npc* fresh = sim.spawn_one(*spawn, *map);
				const bool spawned = fresh != nullptr && fresh->test_spawn && sim.m_alive_per_spawn[spawn_id] == 1;
				sim.refresh_live_creatures();
				const bool retired = sim.m_alive_per_spawn[spawn_id] == 0;
				// Just this spawn's respawn pass, as respawn_creatures makes it for a map with a player.
				sim.respawn_spawn(*spawn, start, true);
				const auto timer = sim.m_spawn_respawn_time.find(spawn_id);
				const bool counting = timer != sim.m_spawn_respawn_time.end();
				const double due = counting ? timer->second : start;
				sim.m_now_seconds = due;
				sim.respawn_spawn(*spawn, due, true);
				check(spawned && retired && counting &&
				          sim.m_alive_per_spawn[spawn_id] == 1,
				      "test spawns: a reload's swap retires the live test creature and its spawn respawns it after "
				      "its delay");
			}
		}

		// Not valid json: one warning, no test spawns, and the load still succeeds.
		write_file("{ not json");
		creature_service broken;
		check(broken.load(world, test_spawns) && test_spawns_of(broken).empty() &&
		          broken.spawns().size() == plain.spawns().size(),
		      "test spawns: a file that is not json loads no test spawns and never fails the load");

		return check.ok();
	}
#endif

} // namespace hb::server
