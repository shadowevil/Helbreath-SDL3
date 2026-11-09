#include "world_runtime.h"
#include "world_runtime_self_test_ids.h"

#include "shared/util/log.h"
#include "shared/util/self_test.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <utility>
#include <vector>

// HB-0794: the player statistics' self-test - the store and file format on their own, the taps on a live world, then
// the statistics wire, the owner's view and the Statistics tab subscription.
// Debug builds only. Member declared in world_runtime.h.

#ifdef DEF_CLAUDE_TESTING

namespace hb::server
{

	namespace
	{

		// The repo's server scratch (.claude/scratch/server) above the run folder; empty when there is none.
		[[nodiscard]] std::filesystem::path statistics_scratch_root()
		{
			std::error_code probe;
			for (std::filesystem::path at = std::filesystem::current_path(probe); !at.empty(); at = at.parent_path())
			{
				if (std::filesystem::is_directory(at / ".claude" / "scratch", probe))
				{
					return at / ".claude" / "scratch" / "server";
				}
				if (at == at.parent_path())
				{
					break;
				}
			}
			return {};
		}

		[[nodiscard]] std::optional<statistics_document> read_statistics(const std::filesystem::path& file)
		{
			std::ifstream in(file, std::ios::binary);
			if (!in)
			{
				return std::nullopt;
			}
			const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
			return player_statistics_store::parse(bytes);
		}

		void write_statistics(const std::filesystem::path& file, const statistics_document& document)
		{
			std::ofstream out(file, std::ios::binary | std::ios::trunc);
			out << player_statistics_store::serialize(document);
		}

		[[nodiscard]] statistics_session closed_session(std::uint64_t id)
		{
			statistics_session session;
			session.session_id = id;
			session.started_at = static_cast<std::int64_t>(id);
			session.last_flush_at = static_cast<std::int64_t>(id);
			session.ended_at = static_cast<std::int64_t>(id);
			return session;
		}

		// Both clocks `millis` past their own epochs: the stamps and the time played move together.
		[[nodiscard]] statistics_time at_ms(std::int64_t millis)
		{
			return {hb::shared::util::unix_millis{std::chrono::milliseconds{millis}},
			        std::chrono::steady_clock::time_point{std::chrono::milliseconds{millis}}};
		}

		void touch(const std::filesystem::path& file, std::string_view text)
		{
			std::ofstream(file, std::ios::binary | std::ios::trunc) << text;
		}

		// The statistics_snapshot messages among `sent`.
		[[nodiscard]] std::vector<hb::shared::net::statistics_snapshot> snapshots_in(
			const std::vector<hb::shared::net::message>& sent)
		{
			std::vector<hb::shared::net::statistics_snapshot> found;
			for (const hb::shared::net::message& one : sent)
			{
				if (auto snapshot = hb::shared::net::statistics_snapshot::deserialize(one))
				{
					found.push_back(std::move(*snapshot));
				}
			}
			return found;
		}

		// A wire block's value for a stat, 0 when absent.
		[[nodiscard]] std::uint64_t wire_stat(const hb::shared::net::statistics_block& block, statistic id)
		{
			const auto found = std::ranges::find(block.stats, static_cast<std::uint8_t>(id),
			                                     &hb::shared::net::statistics_stat_entry::id);
			return found != block.stats.end() ? found->value : 0;
		}

		// A message of the snapshot id carrying `body`, for the refusal checks.
		[[nodiscard]] hb::shared::net::message snapshot_wire(const std::vector<std::uint8_t>& body)
		{
			hb::shared::net::message built = hb::shared::net::statistics_snapshot{}.serialize();
			built.payload.resize(hb::shared::net::message_id_size);
			built.payload.insert(built.payload.end(), body.begin(), body.end());
			return built;
		}

	} // namespace

	bool world_runtime::self_test_player_statistics(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		const std::filesystem::path scratch = statistics_scratch_root();
		if (scratch.empty())
		{
			log::info("self-test skip: the player statistics test found no .claude/scratch above the run folder");
			return true;
		}
		const std::filesystem::path root = scratch / std::format("self_test_statistics_{}", world.schema_name());
		// Removed on every way out, a failed check included.
		struct remove_on_exit
		{
			const std::filesystem::path& path;
			~remove_on_exit()
			{
				std::error_code ignored;
				std::filesystem::remove_all(path, ignored);
			}
		} cleanup{root};
		std::error_code made;
		std::filesystem::remove_all(root, made);
		std::filesystem::create_directories(root, made);
		check(!made, "player statistics: the scratch folder is made");
		if (made)
		{
			return check.ok();
		}

		const int kept = statistics_tuning{}.sessions_kept;

		// 1. THE CAP AND THE REPLAYED CLOSE, on a document: five kept, the sixth-oldest dropped, a repeat ignored.
		{
			statistics_document document;
			for (std::uint64_t id = 1; id <= static_cast<std::uint64_t>(kept); ++id)
			{
				static_cast<void>(player_statistics_store::close_into_recent(document, closed_session(id), kept));
			}
			const std::uint64_t sixth_id = static_cast<std::uint64_t>(kept) + 1;
			const bool sixth = player_statistics_store::close_into_recent(document, closed_session(sixth_id), kept);
			check(sixth && document.recent_sessions.size() == static_cast<std::size_t>(kept) &&
			          document.recent_sessions.front().session_id == sixth_id &&
			          document.recent_sessions.back().session_id == 2,
			      "player statistics: a sixth closed session goes first and the oldest is dropped");
			const bool replayed = player_statistics_store::close_into_recent(document, closed_session(sixth_id), kept);
			check(!replayed && document.recent_sessions.size() == static_cast<std::size_t>(kept),
			      "player statistics: a replayed close of a session already kept changes nothing");
		}

		// 2. THE FILE ROUND TRIP: every field, a stat and a table row, an unknown id kept.
		{
			constexpr std::uint32_t unknown_id = 250;
			statistics_document document;
			document.character_id = 42;
			document.character_created_at = 900;
			document.updated_at = 1000;
			document.lifetime.stats[static_cast<std::uint32_t>(statistic::creature_kills)] = 7;
			document.lifetime.stats[unknown_id] = 3;
			document.lifetime.tables[static_cast<std::uint32_t>(statistic_table::kills_by_creature)][12] = 7;
			document.session = closed_session(9);
			document.session->ended_at = 0;
			document.recent_sessions.push_back(closed_session(8));
			const std::optional<statistics_document> back =
				player_statistics_store::parse(player_statistics_store::serialize(document));
			check(back.has_value() && back->character_id == 42 && back->character_created_at == 900 &&
			          back->updated_at == 1000 && back->lifetime.stat(statistic::creature_kills) == 7 &&
			          back->lifetime.stats.at(unknown_id) == 3 &&
			          back->lifetime.row(statistic_table::kills_by_creature, 12) == 7 && back->session.has_value() &&
			          back->session->session_id == 9 && back->session->ended_at == 0 &&
			          back->recent_sessions.size() == 1 && back->recent_sessions.front().ended_at == 8,
			      "player statistics: serialize then parse keeps every field, and an id this build does not know");
			check(!player_statistics_store::parse("{ not json").has_value() &&
			          !player_statistics_store::parse(R"({"format": 2})").has_value(),
			      "player statistics: a broken file and another format do not parse");
		}

		// 3. PLAY TIME AND MAP TIME, on the steady clock at each flush and the close; the remainder carries.
		{
			constexpr std::int64_t character = self_test_ids::statistics_character;
			constexpr std::int64_t map_a = 11;
			constexpr std::int64_t map_b = 12;
			constexpr std::int64_t start_ms = 1'800'000'000'000;
			const std::uint32_t map_a_key = static_cast<std::uint32_t>(map_a);
			const std::uint32_t map_b_key = static_cast<std::uint32_t>(map_b);
			player_statistics_store store;
			store.open(root);
			const std::uint64_t first_id = store.begin(character, map_a, at_ms(start_ms));
			store.flush_all(at_ms(start_ms + 2'500));
			store.drain();
			const std::optional<statistics_document> flushed = read_statistics(store.file_of(character));
			const bool two = flushed.has_value() && flushed->session.has_value() &&
			                 flushed->session->session_id == first_id &&
			                 flushed->session->counters.stat(statistic::seconds_played) == 2 &&
			                 flushed->lifetime.stat(statistic::seconds_played) == 2;
			store.map_changed(character, map_b, at_ms(start_ms + 3'000));
			store.end(character, first_id, at_ms(start_ms + 4'000));
			store.drain();
			const std::optional<statistics_document> file = read_statistics(store.file_of(character));
			const bool closed = file.has_value() && !file->session.has_value() && file->recent_sessions.size() == 1;
			check(two, "player statistics: a flush writes the session block and lifetime with the seconds so far");
			check(closed && file->lifetime.stat(statistic::seconds_played) == 4 &&
			          file->recent_sessions.front().counters.stat(statistic::seconds_played) == 4 &&
			          file->lifetime.row(statistic_table::seconds_on_map, map_a_key) == 3 &&
			          file->lifetime.row(statistic_table::seconds_on_map, map_b_key) == 1 &&
			          file->lifetime.stat(statistic::map_changes) == 1 &&
			          file->lifetime.stat(statistic::sessions) == 1,
			      "player statistics: play time accrues per flush and at the close, split by map, in both blocks");
			check(closed && file->recent_sessions.front().ended_at == (start_ms + 4'000) / 1000 &&
			          file->recent_sessions.front().started_at == start_ms / 1000,
			      "player statistics: the closed session carries its start and its end, in Unix seconds");
			if (!closed)
			{
				return check.ok();
			}

			// 4. THE CRASH CLOSE: a file left with a session open closes it as of its last flush at the next entry.
			constexpr std::uint64_t crashed_id = 1'700'000'000'000;
			constexpr std::int64_t crashed_flush = 1'700'000'100;
			statistics_document left = *file;
			statistics_session open_session = closed_session(crashed_id);
			open_session.last_flush_at = crashed_flush;
			open_session.ended_at = 0;
			left.session = open_session;
			write_statistics(store.file_of(character), left);
			const std::uint64_t second_id = store.begin(character, map_a, at_ms(start_ms + 10'000));
			store.drain();
			const std::optional<statistics_document> recovered = read_statistics(store.file_of(character));
			check(recovered.has_value() && !recovered->session.has_value() && recovered->recent_sessions.size() == 2 &&
			          recovered->recent_sessions.front().session_id == crashed_id &&
			          recovered->recent_sessions.front().ended_at == crashed_flush,
			      "player statistics: a session a crash left open closes at the next entry, ended at its last flush");

			// A logout carrying another session's id (a second connection) ends nothing.
			store.end(character, second_id + 1, at_ms(start_ms + 10'500));
			check(store.is_live(character), "player statistics: a logout of another session leaves the live one open");
			store.end(character, second_id, at_ms(start_ms + 11'000));
			store.drain();

			// And a leftover whose id is already kept (a close replayed) adds no second copy.
			std::optional<statistics_document> again = read_statistics(store.file_of(character));
			const std::size_t before = again.has_value() ? again->recent_sessions.size() : 0;
			if (again.has_value() && !again->recent_sessions.empty())
			{
				again->session = again->recent_sessions.back();
				write_statistics(store.file_of(character), *again);
			}
			const std::uint64_t third_id = store.begin(character, map_a, at_ms(start_ms + 20'000));
			store.drain();
			const std::optional<statistics_document> replayed = read_statistics(store.file_of(character));
			check(again.has_value() && replayed.has_value() && replayed->recent_sessions.size() == before &&
			          !replayed->session.has_value(),
			      "player statistics: a leftover session already in recent_sessions is not added twice");
			store.end(character, third_id, at_ms(start_ms + 21'000));
			store.drain();
		}

		// 5. A FILE THAT CANNOT BE TRUSTED: a broken one moves aside under a free name; an unreadable one is never
		// written over; one of an earlier character with the same id moves aside.
		{
			constexpr std::int64_t broken_character = self_test_ids::statistics_broken_character;
			constexpr std::int64_t unreadable_character = self_test_ids::statistics_unreadable_character;
			constexpr std::int64_t reused_character = self_test_ids::statistics_reused_character;
			constexpr std::int64_t reused_created_at = 2'000;
			constexpr std::int64_t earlier_created_at = 1'000;
			const std::filesystem::path first_broken = root / std::format("{}.broken.json", broken_character);
			const std::filesystem::path second_broken = root / std::format("{}.broken1.json", broken_character);
			touch(first_broken, "kept");
			touch(root / std::format("{}.json", broken_character), "{ not json");
			std::error_code probe;
			// A folder where the file should be: it exists, yet it cannot be read as one.
			const std::filesystem::path unreadable = root / std::format("{}.json", unreadable_character);
			std::filesystem::create_directories(unreadable, probe);
			statistics_document earlier;
			earlier.character_id = reused_character;
			earlier.character_created_at = earlier_created_at;
			earlier.lifetime.stats[static_cast<std::uint32_t>(statistic::creature_kills)] = 9;
			write_statistics(root / std::format("{}.json", reused_character), earlier);

			player_statistics_store store;
			store.open(root);
			std::unordered_map<std::int64_t, std::int64_t> existing{{broken_character, 1},
			                                                        {unreadable_character, 1},
			                                                        {reused_character, reused_created_at}};
			store.sweep(std::move(existing));
			const statistics_time start = at_ms(1'800'000'000'000);
			for (const std::int64_t character : {broken_character, unreadable_character, reused_character})
			{
				const std::uint64_t id = store.begin(character, 1, start);
				store.add(character, statistic::creature_kills);
				store.end(character, id, start);
			}
			store.drain();
			std::ifstream kept_first(first_broken, std::ios::binary);
			const std::string first_text((std::istreambuf_iterator<char>(kept_first)), std::istreambuf_iterator<char>());
			const std::optional<statistics_document> fresh = read_statistics(store.file_of(broken_character));
			check(first_text == "kept" && std::filesystem::exists(second_broken, probe) && fresh.has_value() &&
			          fresh->lifetime.stat(statistic::creature_kills) == 1,
			      "player statistics: a broken file moves aside under the next free name and a fresh statistics starts");
			check(std::filesystem::is_directory(unreadable, probe),
			      "player statistics: a file that cannot be read is never written over");
			const std::optional<statistics_document> reused = read_statistics(store.file_of(reused_character));
			check(reused.has_value() && reused->character_created_at == reused_created_at &&
			          reused->lifetime.stat(statistic::creature_kills) == 1 &&
			          std::filesystem::exists(root / std::format("{}.broken.json", reused_character), probe),
			      "player statistics: an earlier character's file under a reused id moves aside, never continued");
		}

		// 6. THE BOOT SWEEP: a gone character's files go, a live one's stay, a file of another name is left alone;
		// a read that found no characters deletes nothing.
		{
			constexpr std::int64_t live_character = self_test_ids::statistics_live_character;
			constexpr std::int64_t gone_character = self_test_ids::statistics_gone_character;
			const std::filesystem::path live_file = root / std::format("{}.json", live_character);
			const std::filesystem::path gone_file = root / std::format("{}.json", gone_character);
			const std::filesystem::path gone_broken = root / std::format("{}.broken3.json", gone_character);
			const std::filesystem::path other = root / "notes.txt";
			for (const std::filesystem::path& file : {live_file, gone_file, gone_broken, other})
			{
				touch(file, "{}");
			}
			player_statistics_store store;
			store.open(root);
			store.sweep({});
			store.drain();
			std::error_code probe;
			check(std::filesystem::exists(live_file, probe) && std::filesystem::exists(gone_file, probe) &&
			          std::filesystem::exists(gone_broken, probe),
			      "player statistics: a characters read of no rows beside statistics files deletes nothing");
			std::unordered_map<std::int64_t, std::int64_t> existing{{live_character, 1}};
			store.sweep(std::move(existing));
			store.drain();
			check(std::filesystem::exists(live_file, probe) && !std::filesystem::exists(gone_file, probe) &&
			          !std::filesystem::exists(gone_broken, probe) && std::filesystem::exists(other, probe),
			      "player statistics: the sweep removes only the files of characters that no longer exist");
		}

		// 7. THE TAPS ON A LIVE WORLD: a hit, a kill, an item use and a death, then the logout's close.
		{
			constexpr int field_half = 2;
			constexpr std::int64_t character_id = self_test_ids::statistics_character_id;
			constexpr std::uint32_t dummy_guid = creature_guid_base + self_test_ids::statistics_character_id;
			constexpr std::uint32_t object_id_floor = 7940;
			constexpr int potion_id = self_test_ids::statistics_potion_id;
			constexpr int heal_effect_id = self_test_ids::statistics_heal_effect_id;
			constexpr std::uint64_t potion_row_id = 794'001;
			constexpr std::int64_t minted_row_id_floor = 795'000;
			constexpr int blow = 5;
			constexpr double now = 10.0;

			self_test_rig rig(world, maps);
			const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
			check(rig.loaded && field.has_value(), "player statistics: the catalogs load and a map has clear ground");
			if (!rig.loaded || !field.has_value())
			{
				return check.ok();
			}
			world_runtime& sim = *rig.sim;
			const game::tile_coord centre = field->centre;
			effect_definition heal;
			heal.id = heal_effect_id;
			heal.kind = static_cast<int>(game::item_effect::heal);
			heal.trigger = static_cast<int>(game::effect_trigger::on_item_use);
			heal.value_min = 1;
			heal.value_max = 1;
			rig.items.self_test_define_effect(heal);
			item_definition potion;
			potion.id = potion_id;
			potion.item_name = "self_test_statistics_potion";
			potion.item_type = static_cast<int>(game::item_type::consumable);
			potion.max_stack = 1;
			potion.max_usage = 1;
			potion.effect_ids.front() = heal_effect_id;
			rig.items.self_test_define(potion);

			sim.m_statistics.open(root);
			sim.m_clients.reserve(1);
			sim.m_next_object_id = std::max(sim.m_next_object_id, object_id_floor);
			static_cast<void>(sim.m_item_ids.self_test_seed(minted_row_id_floor));
			stored_item potion_row;
			potion_row.row_id = static_cast<std::int64_t>(potion_row_id);
			potion_row.item_id = potion_id;
			potion_row.quantity = 1;
			potion_row.location = static_cast<std::int64_t>(location_inventory);
			client_session* entered = sim.self_test_log_in(character_id, field->identity, centre, {potion_row});
			check(entered != nullptr && sim.m_statistics.is_live(character_id) && entered->statistics_session_id != 0,
			      "player statistics: a world entry starts the character's session");
			if (entered == nullptr || !sim.m_statistics.is_live(character_id))
			{
				return check.ok();
			}
			client_session& player = *entered;
			player.arrival_grace_until = 0.0;

			npc placed = self_test_creature(dummy_guid, field->identity.id, centre.x, centre.y + 1);
			placed.entity.set_faction(game::faction::enemy);
			npc& dummy = sim.add_npc(std::move(placed), now);
			const int creature_type = dummy.creature_id;
			static_cast<void>(
				sim.apply_health_delta(dummy, -blow, struck_by(player), nullptr, now, damage_delivery::melee));

			// HB-0880: two kills of the same type, each counted once - a melee kill that pays experience, and a spell
			// outcome that grants none (Blizzard's shape: the funnel names the caster by id only).
			constexpr std::uint32_t melee_victim_guid = dummy_guid + 1;
			constexpr std::uint32_t spell_victim_guid = dummy_guid + 2;
			constexpr int spell_victim_dx = 2;
			constexpr double settle_seconds = 5.0;
			constexpr int last_hp = 1; // any landed missile kills it
			const auto add_frail = [&](std::uint32_t guid, int x, int y, int hp) -> npc&
			{
				npc frail = self_test_creature(guid, field->identity.id, x, y);
				frail.entity.set_faction(game::faction::enemy);
				frail.max_hp = hp;
				frail.current_hp = hp;
				return sim.add_npc(std::move(frail), now);
			};
			npc& melee_victim = add_frail(melee_victim_guid, centre.x - 1, centre.y, blow);
			const health_outcome melee_kill = sim.apply_health_delta(melee_victim, -blow, struck_by(player), nullptr,
			                                                         now, damage_delivery::melee);
			const spell_definition* missile = rig.spells.definition_of_name("magic_missile");
			bool spell_killed = false;
			bool spell_paid_nothing = false;
			if (missile != nullptr)
			{
				spell_definition no_experience = *missile;
				for (spell_outcome_def& outcome : no_experience.outcomes)
				{
					outcome.grants_experience = false;
				}
				static_cast<void>(add_frail(spell_victim_guid, centre.x + spell_victim_dx, centre.y, last_hp));
				const std::uint64_t experience_before = player.experience;
				sim.schedule_spell_cast(sim.player_cast_caster(player, false, true, false), &player, no_experience,
				                        centre.x + spell_victim_dx, centre.y, sim.m_next_cast_id++, std::string_view(),
				                        now);
				sim.advance_pending_casts(now + settle_seconds);
				const npc* struck = sim.find_npc(spell_victim_guid);
				spell_killed = struck != nullptr && struck->dead;
				spell_paid_nothing = player.experience == experience_before;
			}
			check(melee_kill.killed && missile != nullptr && spell_killed && spell_paid_nothing,
			      "player statistics: a melee kill and a no-experience spell kill both land (the spell pays nothing)");
			// A summon's kill counts for nobody: the totals below stay at the two kills above.
			npc summoned = self_test_creature(dummy_guid + 3, field->identity.id, centre.x - 2, centre.y);
			summoned.entity.set_faction(game::faction::enemy);
			summoned.max_hp = last_hp;
			summoned.current_hp = last_hp;
			summoned.summoner_character_id = character_id;
			npc& summon_victim = sim.add_npc(std::move(summoned), now);
			const health_outcome summon_kill = sim.apply_health_delta(summon_victim, -last_hp, struck_by(player),
			                                                          nullptr, now, damage_delivery::melee);
			check(summon_kill.killed, "player statistics: a summoned creature dies to the blow (it counts as no kill)");
			sim.handle_use_item(player, net::use_item_request{.row_id = potion_row_id}, now);
			const int hp = player.current_hp;
			// looked up again: the adds above may have moved the roster
			const npc& killer_dummy = *sim.find_npc(dummy_guid);
			static_cast<void>(sim.apply_health_delta(player, -(hp + blow), struck_by(killer_dummy), nullptr, now,
			                                         damage_delivery::other));

			// The session block after a flush, as the writer folded the taps into it.
			sim.m_statistics.flush_all(statistics_time::now());
			sim.m_statistics.drain();
			const std::optional<statistics_document> flushed = read_statistics(sim.m_statistics.file_of(character_id));
			const bool has_session = flushed.has_value() && flushed->session.has_value();
			const statistics_totals empty;
			const statistics_totals& session = has_session ? flushed->session->counters : empty;
			const std::uint32_t type_key = static_cast<std::uint32_t>(creature_type);
			const std::uint32_t potion_key = static_cast<std::uint32_t>(potion_id);
			constexpr std::uint64_t player_kills = 2; // the melee kill and the spell kill
			constexpr int dealing_blows = 2; // the dummy's and the melee kill's; a no-experience spell names no session
			const std::uint64_t dealt = static_cast<std::uint64_t>(blow * dealing_blows + last_hp); // + the summon's 1 hp
			check(has_session && session.stat(statistic::creature_kills) == player_kills &&
			          session.row(statistic_table::kills_by_creature, type_key) == player_kills,
			      "player statistics: every player kill counts once, experience or not, in the total and by creature (HB-0880)");
			check(session.stat(statistic::damage_dealt_creatures) == dealt &&
			          session.row(statistic_table::damage_to_creature, type_key) == dealt,
			      "player statistics: the HP a blow took off a creature counts, in the total and by creature");
			check(session.row(statistic_table::item_uses, potion_key) == 1,
			      "player statistics: the potion's use counts by item id");
			check(player.dead && session.stat(statistic::deaths_by_creature) == 1 &&
			          session.stat(statistic::deaths_other) == 0 &&
			          session.row(statistic_table::deaths_to_creature, type_key) == 1 &&
			          session.stat(statistic::damage_taken_creatures) == static_cast<std::uint64_t>(hp),
			      "player statistics: the death counts by its killing blow's cause, and the HP lost as taken");

			sim.on_map_left(player, map_change_reason::logout);
			sim.m_statistics.drain();
			const std::optional<statistics_document> file = read_statistics(sim.m_statistics.file_of(character_id));
			check(!sim.m_statistics.is_live(character_id) && file.has_value() && !file->session.has_value() &&
			          file->recent_sessions.size() == 1 &&
			          file->recent_sessions.front().counters.stat(statistic::creature_kills) == player_kills &&
			          file->lifetime.stat(statistic::creature_kills) == player_kills &&
			          file->lifetime.row(statistic_table::item_uses, potion_key) == 1 &&
			          file->lifetime.stat(statistic::deaths_by_creature) == 1 &&
			          file->lifetime.stat(statistic::sessions) == 1,
			      "player statistics: logout closes the session into recent_sessions with lifetime in the same file");
		}

		// 8. THE WIRE (HB-0794): the ids, both messages round-trip, the caps hold and a count past one is refused.
		{
			check(static_cast<int>(net::message_id::statistics_request) == 0x023B &&
			          static_cast<int>(net::message_id::statistics_snapshot) == 0x023C,
			      "statistics wire: the request is 0x023B and the snapshot 0x023C");
			const net::statistics_request closed{.subscribe = net::statistics_request::unsubscribe_value};
			check(net::statistics_request::deserialize(closed.serialize()) == closed &&
			          net::statistics_request::deserialize(net::statistics_request{}.serialize()) ==
			              net::statistics_request{},
			      "statistics wire: the request round-trips");

			net::statistics_snapshot sample;
			sample.session.stats = {{.id = 1, .value = 4}, {.id = 9, .value = 1'000'000'000'000}};
			sample.session.tables = {{.table_id = 1, .rows = {{.key = 7, .value = 3}, {.key = 70'000, .value = 1}}}};
			sample.lifetime.stats = {{.id = 36, .value = 12}};
			net::message packed = sample.serialize();
			check(net::statistics_snapshot::deserialize(packed) == sample,
			      "statistics wire: a snapshot round-trips, session then lifetime");
			packed.payload.push_back(0);
			check(!net::statistics_snapshot::deserialize(packed).has_value(),
			      "statistics wire: a trailing byte is refused");
			check(net::statistics_snapshot::deserialize(net::statistics_snapshot{}.serialize()) ==
			          net::statistics_snapshot{},
			      "statistics wire: two empty blocks round-trip");

			constexpr std::uint8_t over_stats = static_cast<std::uint8_t>(net::max_statistics_stats_per_block + 1);
			constexpr std::uint8_t over_tables = static_cast<std::uint8_t>(net::max_statistics_tables_per_block + 1);
			constexpr std::uint16_t over_rows = static_cast<std::uint16_t>(net::max_statistics_rows_per_table + 1);
			// A long zero tail, so only the count can refuse.
			std::vector<std::uint8_t> zeros(net::statistics_block_max_wire_size, 0);
			std::vector<std::uint8_t> many_stats = zeros;
			many_stats.front() = over_stats;
			std::vector<std::uint8_t> many_tables = zeros;
			many_tables[1] = over_tables; // no stats, then the table count
			std::vector<std::uint8_t> many_rows = zeros;
			many_rows[1] = 1; // one table
			many_rows[2] = 1; // its id
			constexpr std::uint16_t low_byte_mask = 0xFF;
			constexpr int byte_bits = 8;
			many_rows[3] = static_cast<std::uint8_t>(over_rows & low_byte_mask); // the u16 row count, little-endian
			many_rows[4] = static_cast<std::uint8_t>(over_rows >> byte_bits);
			check(!net::statistics_snapshot::deserialize(snapshot_wire(many_stats)).has_value() &&
			          !net::statistics_snapshot::deserialize(snapshot_wire(many_tables)).has_value() &&
			          !net::statistics_snapshot::deserialize(snapshot_wire(many_rows)).has_value(),
			      "statistics wire: a stat, table or row count past its cap is refused");

			// The block builder: zero and unknown ids dropped, a long table cut to its highest rows in key order.
			constexpr std::uint32_t unknown_id = 250;
			constexpr std::uint32_t long_table_rows = 250;
			statistics_totals totals;
			totals.stats[static_cast<std::uint32_t>(statistic::creature_kills)] = 2;
			totals.stats[static_cast<std::uint32_t>(statistic::deaths_other)] = 0;
			totals.stats[unknown_id] = 5;
			totals.tables[unknown_id][1] = 1;
			std::map<std::uint32_t, std::uint64_t>& long_table =
				totals.tables[static_cast<std::uint32_t>(statistic_table::item_uses)];
			for (std::uint32_t key = 1; key <= long_table_rows; ++key)
			{
				long_table[key] = key; // the highest values are the highest keys
			}
			const net::statistics_block block = player_statistics_store::wire_block_of(totals);
			const bool one_stat = block.stats.size() == 1 && wire_stat(block, statistic::creature_kills) == 2;
			const bool one_table = block.tables.size() == 1 &&
			                       block.tables.front().table_id == static_cast<std::uint8_t>(statistic_table::item_uses);
			const std::vector<net::statistics_row> empty_rows;
			const std::vector<net::statistics_row>& rows = one_table ? block.tables.front().rows : empty_rows;
			const std::uint32_t lowest_kept = long_table_rows - static_cast<std::uint32_t>(net::max_statistics_rows_per_table) + 1;
			check(one_stat && one_table, "statistics wire: zero values and ids this build does not know are left out");
			check(rows.size() == net::max_statistics_rows_per_table && rows.front().key == lowest_kept &&
			          rows.back().key == long_table_rows &&
			          std::ranges::is_sorted(rows, {}, &net::statistics_row::key),
			      "statistics wire: a table past the row cap keeps its highest values, in key order");

			// Every known id at its cap in both blocks still fits one frame.
			statistics_totals full;
			for (std::uint32_t id = 1; id < statistic_slots; ++id)
			{
				full.stats[id] = std::numeric_limits<std::uint64_t>::max();
			}
			for (std::uint32_t table = 1; table < statistic_table_slots; ++table)
			{
				for (std::uint32_t key = 1; key <= long_table_rows; ++key)
				{
					full.tables[table][key] = key;
				}
			}
			const net::statistics_snapshot biggest{.session = player_statistics_store::wire_block_of(full),
			                                       .lifetime = player_statistics_store::wire_block_of(full)};
			const net::message biggest_wire = biggest.serialize();
			check(biggest_wire.payload.size() <= net::max_payload_size &&
			          net::statistics_snapshot::deserialize(biggest_wire) == biggest,
			      std::format("statistics wire: every id at its cap is {} bytes, inside the {} byte frame",
			                  biggest_wire.payload.size(), net::max_payload_size));

			// The map roster resource: rows round-trip in order; a name past map_name_size makes the blob no rows.
			const std::vector<net::map_roster_cache_row> roster = {{.map_id = 1, .map_name = "aresden"},
			                                                       {.map_id = 70'000, .map_name = "elvine"}};
			check(static_cast<std::uint16_t>(net::cache_resource::map_roster) == 30 &&
			          !net::is_localized_cache_resource(net::cache_resource::map_roster) &&
			          net::parse_map_roster_blob(net::serialize_map_roster_blob(roster)) == roster,
			      "map roster: resource 30, a structure, and its rows round-trip");
			const std::vector<net::map_roster_cache_row> too_long = {
				{.map_id = 2, .map_name = std::string(net::map_name_size + 1, 'm')}};
			check(net::parse_map_roster_blob(net::serialize_map_roster_blob(too_long)).empty(),
			      "map roster: a name past map_name_size is refused");

			// The cache count follows the enum: every resource fits a handshake, one more is refused or thrown.
			check(net::max_cache_resources == static_cast<std::size_t>(net::cache_resource::id_end) - net::cache_resource_first_id &&
			          static_cast<std::size_t>(net::cache_resource::map_roster) <= net::max_cache_resources,
			      "cache count: max_cache_resources is the highest resource id (ids run from 1)");
			net::cache_sync_request every;
			every.locale = std::string(net::cache_default_locale);
			every.resources.resize(net::max_cache_resources);
			const std::optional<net::cache_sync_request> whole = net::cache_sync_request::deserialize(every.serialize());
			net::message one_more = every.serialize();
			constexpr std::size_t count_offset = net::message_id_size + sizeof(std::uint16_t) + net::cache_default_locale.size();
			one_more.payload[count_offset] = static_cast<std::uint8_t>(net::max_cache_resources + 1);
			one_more.payload.resize(one_more.payload.size() + sizeof(std::uint16_t) + sizeof(std::uint64_t), 0);
			bool thrown = false;
			every.resources.emplace_back();
			try
			{
				static_cast<void>(every.serialize());
			}
			catch (const std::length_error&)
			{
				thrown = true;
			}
			check(whole.has_value() && whole->resources.size() == net::max_cache_resources &&
			          !net::cache_sync_request::deserialize(one_more).has_value() && thrown,
			      "cache count: a handshake naming more resources than exist is refused on read and thrown on send");
		}

		// 9. THE VIEW: the file's lifetime plus what was handed over plus what was not, with no file read on the tick;
		// an unreadable file still shows what this session counted.
		{
			constexpr std::int64_t character = self_test_ids::statistics_character_2;
			constexpr std::int64_t unreadable_character = self_test_ids::statistics_unreadable_character_2;
			constexpr std::uint64_t stored_kills = 5;
			constexpr std::uint64_t flushed_kills = 2;
			constexpr std::uint64_t unflushed_kills = 3;
			const statistics_time start = at_ms(1'800'000'000'000);
			statistics_document stored;
			stored.character_id = character;
			stored.lifetime.stats[static_cast<std::uint32_t>(statistic::creature_kills)] = stored_kills;
			write_statistics(root / std::format("{}.json", character), stored);
			std::error_code probe;
			std::filesystem::create_directories(root / std::format("{}.json", unreadable_character), probe);

			player_statistics_store store;
			store.open(root);
			statistics_view view;
			check(store.view(character, start, view) == statistics_view_state::offline,
			      "statistics view: a character with no session open is offline");
			const std::uint64_t id = store.begin(character, 1, start);
			const std::uint64_t unreadable_id = store.begin(unreadable_character, 1, start);
			store.drain(); // both entry reads land
			// A view of one character takes both reads; the flush pass still hears that they landed, once.
			statistics_view first_look;
			const bool took = store.view(character, start, first_look) == statistics_view_state::ready;
			const bool heard = store.take_landed();
			check(took && heard && !store.take_landed(),
			      "statistics view: a read another view took is still reported to the flush pass, once");
			store.add(character, statistic::creature_kills, flushed_kills);
			store.flush_all(start);
			store.add(character, statistic::creature_kills, unflushed_kills);
			store.add(character, statistic_table::kills_by_creature, 12, unflushed_kills);
			const bool ready = store.view(character, start, view) == statistics_view_state::ready;
			const std::uint64_t first_revision = view.revision;
			store.drain();
			const std::optional<statistics_document> file = read_statistics(store.file_of(character));
			const std::uint64_t written = file.has_value() ? file->lifetime.stat(statistic::creature_kills) : 0;
			check(ready && view.session.stat(statistic::creature_kills) == flushed_kills + unflushed_kills &&
			          view.lifetime.stat(statistic::creature_kills) == stored_kills + flushed_kills + unflushed_kills &&
			          written + unflushed_kills == view.lifetime.stat(statistic::creature_kills) &&
			          view.lifetime.row(statistic_table::kills_by_creature, 12) == unflushed_kills &&
			          view.session.stat(statistic::sessions) == 1,
			      std::format("statistics view: session and lifetime are the written totals plus the unflushed "
			                  "change (lifetime {}, file {})",
			                  view.lifetime.stat(statistic::creature_kills), written));
			// Seconds later: the play time shows, but it alone is no change (the client ticks its time tile itself).
			constexpr std::uint64_t later_seconds = 5;
			const std::chrono::seconds later_by{later_seconds};
			const statistics_time later{start.wall + later_by, start.steady + later_by};
			statistics_view again;
			const bool still = store.view(character, later, again) == statistics_view_state::ready &&
			                   again.revision == first_revision &&
			                   again.session.stat(statistic::seconds_played) == later_seconds;
			store.add(character, statistic::chat_lines);
			statistics_view moved;
			check(still && store.view(character, later, moved) == statistics_view_state::ready &&
			          moved.revision != first_revision,
			      "statistics view: play time shows without moving the revision, and a count moves it");

			store.add(unreadable_character, statistic::creature_kills, unflushed_kills);
			statistics_view unreadable_view;
			check(store.view(unreadable_character, start, unreadable_view) == statistics_view_state::ready &&
			          unreadable_view.lifetime.stat(statistic::creature_kills) == unflushed_kills &&
			          unreadable_view.session.stat(statistic::creature_kills) == unflushed_kills,
			      "statistics view: a character whose file cannot be read sees what this session counted");
			store.end(character, id, start);
			store.end(unreadable_character, unreadable_id, start);
			store.drain();
		}

		// 10. THE SUBSCRIPTION on a live world: a snapshot at once, pushes only when something moved, one snapshot
		// per interval however often the tab opens, nothing after a close, a refused value, logout ends it.
		{
			constexpr int field_half = 2;
			constexpr std::int64_t character_id = self_test_ids::statistics_character_id_2;
			constexpr double opened_at = 100.0;
			constexpr double spam_offset = 0.5;
			constexpr int spam_requests = 3;
			const double push = statistics_tuning{}.push_seconds;
			constexpr std::uint8_t refused_value = 2;

			self_test_rig rig(world, maps);
			const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
			if (!rig.loaded || !field.has_value())
			{
				check(false, "statistics push: the catalogs load and a map has clear ground");
				return check.ok();
			}
			world_runtime& sim = *rig.sim;
			sim.m_statistics.open(root);
			sim.m_clients.reserve(1);
			client_session* entered = sim.self_test_log_in(character_id, field->identity, field->centre, {});
			if (entered == nullptr)
			{
				check(false, "statistics push: the player enters the world");
				return check.ok();
			}
			client_session& player = *entered;
			sim.m_statistics.drain(); // the entry read lands
			sim.m_last_statistics_push_seconds = opened_at;
			const auto sent_since = [&player](std::size_t from) { return snapshots_in(self_test_queued_messages(player, from)); };
			const net::statistics_request open_tab{};
			const net::statistics_request close_tab{.subscribe = net::statistics_request::unsubscribe_value};

			std::size_t mark = player.conn.queued_bytes().size();
			sim.handle_statistics_request(player, open_tab, opened_at);
			const std::vector<net::statistics_snapshot> first = sent_since(mark);
			check(player.statistics_subscribed && first.size() == 1 &&
			          wire_stat(first.front().session, statistic::sessions) == 1 &&
			          wire_stat(first.front().lifetime, statistic::sessions) >= 1,
			      "statistics push: opening the tab sends one snapshot at once, the session and the lifetime");
			if (first.size() != 1)
			{
				return check.ok();
			}

			mark = player.conn.queued_bytes().size();
			for (int spam = 0; spam < spam_requests; ++spam)
			{
				sim.handle_statistics_request(player, open_tab, opened_at + spam_offset);
			}
			sim.flush_statistics_pushes(opened_at + spam_offset);
			check(sent_since(mark).empty() && player.statistics_owed,
			      "statistics push: opening it again inside the interval sends nothing until the next pass");
			mark = player.conn.queued_bytes().size();
			sim.flush_statistics_pushes(opened_at + push);
			check(sent_since(mark).size() == 1 && !player.statistics_owed,
			      "statistics push: the owed snapshot goes with the next pass");

			// Nothing counted (play time does not count as a change; section 9 shows it): the pass sends nothing.
			mark = player.conn.queued_bytes().size();
			sim.flush_statistics_pushes(opened_at + 2 * push);
			check(sent_since(mark).empty(), "statistics push: a pass with nothing changed sends nothing");

			sim.m_statistics.add(character_id, statistic::creature_kills);
			mark = player.conn.queued_bytes().size();
			sim.flush_statistics_pushes(opened_at + push * 3);
			const std::vector<net::statistics_snapshot> changed = sent_since(mark);
			check(changed.size() == 1 && wire_stat(changed.front().session, statistic::creature_kills) == 1,
			      "statistics push: a count sends one snapshot at the next pass, carrying it");

			sim.handle_statistics_request(player, close_tab, opened_at + push * 3);
			sim.m_statistics.add(character_id, statistic::creature_kills);
			mark = player.conn.queued_bytes().size();
			sim.handle_statistics_request(player, net::statistics_request{.subscribe = refused_value},
			                              opened_at + push * 4);
			sim.flush_statistics_pushes(opened_at + push * 4);
			check(!player.statistics_subscribed && sent_since(mark).empty(),
			      "statistics push: a closed tab gets no pushes, and a subscribe value other than 0 or 1 is refused");

			sim.handle_statistics_request(player, open_tab, opened_at + push * 5);
			check(player.statistics_subscribed, "statistics push: the tab opens again");
			sim.on_map_left(player, map_change_reason::logout);
			sim.m_statistics.drain();
			check(!player.statistics_subscribed && !player.statistics_owed && player.statistics_sent_revision == 0 &&
			          player.statistics_sent_at < 0.0,
			      "statistics push: leaving the world ends the subscription and forgets what was sent");
		}

		return check.ok();
	}

} // namespace hb::server

#endif
