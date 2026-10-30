#include "world_runtime.h"

#include "shared/util/log.h"
#include "shared/util/self_test.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <utility>
#include <vector>

// HB-0794: the player ledger's self-test - the store and file format on their own, then the taps on a live world.
// Debug builds only. Member declared in world_runtime.h.

#ifdef DEF_CLAUDE_TESTING

namespace hb::server
{

	namespace
	{

		// The repo's server scratch (.claude/scratch/server) above the run folder; empty when there is none.
		[[nodiscard]] std::filesystem::path ledger_scratch_root()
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

		[[nodiscard]] std::optional<ledger_document> read_ledger(const std::filesystem::path& file)
		{
			std::ifstream in(file, std::ios::binary);
			if (!in)
			{
				return std::nullopt;
			}
			const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
			return player_ledger_store::parse(bytes);
		}

		void write_ledger(const std::filesystem::path& file, const ledger_document& document)
		{
			std::ofstream out(file, std::ios::binary | std::ios::trunc);
			out << player_ledger_store::serialize(document);
		}

		[[nodiscard]] ledger_session closed_session(std::uint64_t id)
		{
			ledger_session session;
			session.session_id = id;
			session.started_at = static_cast<std::int64_t>(id);
			session.last_flush_at = static_cast<std::int64_t>(id);
			session.ended_at = static_cast<std::int64_t>(id);
			return session;
		}

		// Both clocks `millis` past their own epochs: the stamps and the time played move together.
		[[nodiscard]] ledger_time at_ms(std::int64_t millis)
		{
			return {hb::shared::util::unix_millis{std::chrono::milliseconds{millis}},
			        std::chrono::steady_clock::time_point{std::chrono::milliseconds{millis}}};
		}

		void touch(const std::filesystem::path& file, std::string_view text)
		{
			std::ofstream(file, std::ios::binary | std::ios::trunc) << text;
		}

	} // namespace

	bool world_runtime::self_test_player_ledger(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		const std::filesystem::path scratch = ledger_scratch_root();
		if (scratch.empty())
		{
			log::info("self-test skip: the player ledger test found no .claude/scratch above the run folder");
			return true;
		}
		const std::filesystem::path root = scratch / std::format("self_test_ledger_{}", world.schema_name());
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
		check(!made, "player ledger: the scratch folder is made");
		if (made)
		{
			return check.ok();
		}

		const int kept = ledger_tuning{}.sessions_kept;

		// 1. THE CAP AND THE REPLAYED CLOSE, on a document: five kept, the sixth-oldest dropped, a repeat ignored.
		{
			ledger_document document;
			for (std::uint64_t id = 1; id <= static_cast<std::uint64_t>(kept); ++id)
			{
				static_cast<void>(player_ledger_store::close_into_recent(document, closed_session(id), kept));
			}
			const std::uint64_t sixth_id = static_cast<std::uint64_t>(kept) + 1;
			const bool sixth = player_ledger_store::close_into_recent(document, closed_session(sixth_id), kept);
			check(sixth && document.recent_sessions.size() == static_cast<std::size_t>(kept) &&
			          document.recent_sessions.front().session_id == sixth_id &&
			          document.recent_sessions.back().session_id == 2,
			      "player ledger: a sixth closed session goes first and the oldest is dropped");
			const bool replayed = player_ledger_store::close_into_recent(document, closed_session(sixth_id), kept);
			check(!replayed && document.recent_sessions.size() == static_cast<std::size_t>(kept),
			      "player ledger: a replayed close of a session already kept changes nothing");
		}

		// 2. THE FILE ROUND TRIP: every field, a stat and a table row, an unknown id kept.
		{
			constexpr std::uint32_t unknown_id = 250;
			ledger_document document;
			document.character_id = 42;
			document.character_created_at = 900;
			document.updated_at = 1000;
			document.lifetime.stats[static_cast<std::uint32_t>(ledger_stat::creature_kills)] = 7;
			document.lifetime.stats[unknown_id] = 3;
			document.lifetime.tables[static_cast<std::uint32_t>(ledger_table::kills_by_creature)][12] = 7;
			document.session = closed_session(9);
			document.session->ended_at = 0;
			document.recent_sessions.push_back(closed_session(8));
			const std::optional<ledger_document> back =
				player_ledger_store::parse(player_ledger_store::serialize(document));
			check(back.has_value() && back->character_id == 42 && back->character_created_at == 900 &&
			          back->updated_at == 1000 && back->lifetime.stat(ledger_stat::creature_kills) == 7 &&
			          back->lifetime.stats.at(unknown_id) == 3 &&
			          back->lifetime.row(ledger_table::kills_by_creature, 12) == 7 && back->session.has_value() &&
			          back->session->session_id == 9 && back->session->ended_at == 0 &&
			          back->recent_sessions.size() == 1 && back->recent_sessions.front().ended_at == 8,
			      "player ledger: serialize then parse keeps every field, and an id this build does not know");
			check(!player_ledger_store::parse("{ not json").has_value() &&
			          !player_ledger_store::parse(R"({"format": 2})").has_value(),
			      "player ledger: a broken file and another format do not parse");
		}

		// 3. PLAY TIME AND MAP TIME, on the steady clock at each flush and the close; the remainder carries.
		{
			constexpr std::int64_t character = 979'401;
			constexpr std::int64_t map_a = 11;
			constexpr std::int64_t map_b = 12;
			constexpr std::int64_t start_ms = 1'800'000'000'000;
			const std::uint32_t map_a_key = static_cast<std::uint32_t>(map_a);
			const std::uint32_t map_b_key = static_cast<std::uint32_t>(map_b);
			player_ledger_store store;
			store.open(root);
			const std::uint64_t first_id = store.begin(character, map_a, at_ms(start_ms));
			store.flush_all(at_ms(start_ms + 2'500));
			store.drain();
			const std::optional<ledger_document> flushed = read_ledger(store.file_of(character));
			const bool two = flushed.has_value() && flushed->session.has_value() &&
			                 flushed->session->session_id == first_id &&
			                 flushed->session->counters.stat(ledger_stat::seconds_played) == 2 &&
			                 flushed->lifetime.stat(ledger_stat::seconds_played) == 2;
			store.map_changed(character, map_b, at_ms(start_ms + 3'000));
			store.end(character, first_id, at_ms(start_ms + 4'000));
			store.drain();
			const std::optional<ledger_document> file = read_ledger(store.file_of(character));
			const bool closed = file.has_value() && !file->session.has_value() && file->recent_sessions.size() == 1;
			check(two, "player ledger: a flush writes the session block and lifetime with the seconds so far");
			check(closed && file->lifetime.stat(ledger_stat::seconds_played) == 4 &&
			          file->recent_sessions.front().counters.stat(ledger_stat::seconds_played) == 4 &&
			          file->lifetime.row(ledger_table::seconds_on_map, map_a_key) == 3 &&
			          file->lifetime.row(ledger_table::seconds_on_map, map_b_key) == 1 &&
			          file->lifetime.stat(ledger_stat::map_changes) == 1 &&
			          file->lifetime.stat(ledger_stat::sessions) == 1,
			      "player ledger: play time accrues per flush and at the close, split by map, in both blocks");
			check(closed && file->recent_sessions.front().ended_at == (start_ms + 4'000) / 1000 &&
			          file->recent_sessions.front().started_at == start_ms / 1000,
			      "player ledger: the closed session carries its start and its end, in Unix seconds");
			if (!closed)
			{
				return check.ok();
			}

			// 4. THE CRASH CLOSE: a file left with a session open closes it as of its last flush at the next entry.
			constexpr std::uint64_t crashed_id = 1'700'000'000'000;
			constexpr std::int64_t crashed_flush = 1'700'000'100;
			ledger_document left = *file;
			ledger_session open_session = closed_session(crashed_id);
			open_session.last_flush_at = crashed_flush;
			open_session.ended_at = 0;
			left.session = open_session;
			write_ledger(store.file_of(character), left);
			const std::uint64_t second_id = store.begin(character, map_a, at_ms(start_ms + 10'000));
			store.drain();
			const std::optional<ledger_document> recovered = read_ledger(store.file_of(character));
			check(recovered.has_value() && !recovered->session.has_value() && recovered->recent_sessions.size() == 2 &&
			          recovered->recent_sessions.front().session_id == crashed_id &&
			          recovered->recent_sessions.front().ended_at == crashed_flush,
			      "player ledger: a session a crash left open closes at the next entry, ended at its last flush");

			// A logout carrying another session's id (a second connection) ends nothing.
			store.end(character, second_id + 1, at_ms(start_ms + 10'500));
			check(store.is_live(character), "player ledger: a logout of another session leaves the live one open");
			store.end(character, second_id, at_ms(start_ms + 11'000));
			store.drain();

			// And a leftover whose id is already kept (a close replayed) adds no second copy.
			std::optional<ledger_document> again = read_ledger(store.file_of(character));
			const std::size_t before = again.has_value() ? again->recent_sessions.size() : 0;
			if (again.has_value() && !again->recent_sessions.empty())
			{
				again->session = again->recent_sessions.back();
				write_ledger(store.file_of(character), *again);
			}
			const std::uint64_t third_id = store.begin(character, map_a, at_ms(start_ms + 20'000));
			store.drain();
			const std::optional<ledger_document> replayed = read_ledger(store.file_of(character));
			check(again.has_value() && replayed.has_value() && replayed->recent_sessions.size() == before &&
			          !replayed->session.has_value(),
			      "player ledger: a leftover session already in recent_sessions is not added twice");
			store.end(character, third_id, at_ms(start_ms + 21'000));
			store.drain();
		}

		// 5. A FILE THAT CANNOT BE TRUSTED: a broken one moves aside under a free name; an unreadable one is never
		// written over; one of an earlier character with the same id moves aside.
		{
			constexpr std::int64_t broken_character = 979'406;
			constexpr std::int64_t unreadable_character = 979'405;
			constexpr std::int64_t reused_character = 979'407;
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
			ledger_document earlier;
			earlier.character_id = reused_character;
			earlier.character_created_at = earlier_created_at;
			earlier.lifetime.stats[static_cast<std::uint32_t>(ledger_stat::creature_kills)] = 9;
			write_ledger(root / std::format("{}.json", reused_character), earlier);

			player_ledger_store store;
			store.open(root);
			std::unordered_map<std::int64_t, std::int64_t> existing{{broken_character, 1},
			                                                        {unreadable_character, 1},
			                                                        {reused_character, reused_created_at}};
			store.sweep(std::move(existing));
			const ledger_time start = at_ms(1'800'000'000'000);
			for (const std::int64_t character : {broken_character, unreadable_character, reused_character})
			{
				const std::uint64_t id = store.begin(character, 1, start);
				store.add(character, ledger_stat::creature_kills);
				store.end(character, id, start);
			}
			store.drain();
			std::ifstream kept_first(first_broken, std::ios::binary);
			const std::string first_text((std::istreambuf_iterator<char>(kept_first)), std::istreambuf_iterator<char>());
			const std::optional<ledger_document> fresh = read_ledger(store.file_of(broken_character));
			check(first_text == "kept" && std::filesystem::exists(second_broken, probe) && fresh.has_value() &&
			          fresh->lifetime.stat(ledger_stat::creature_kills) == 1,
			      "player ledger: a broken file moves aside under the next free name and a fresh ledger starts");
			check(std::filesystem::is_directory(unreadable, probe),
			      "player ledger: a file that cannot be read is never written over");
			const std::optional<ledger_document> reused = read_ledger(store.file_of(reused_character));
			check(reused.has_value() && reused->character_created_at == reused_created_at &&
			          reused->lifetime.stat(ledger_stat::creature_kills) == 1 &&
			          std::filesystem::exists(root / std::format("{}.broken.json", reused_character), probe),
			      "player ledger: an earlier character's file under a reused id moves aside, never continued");
		}

		// 6. THE BOOT SWEEP: a gone character's files go, a live one's stay, a file of another name is left alone;
		// a read that found no characters deletes nothing.
		{
			constexpr std::int64_t live_character = 979'402;
			constexpr std::int64_t gone_character = 979'403;
			const std::filesystem::path live_file = root / std::format("{}.json", live_character);
			const std::filesystem::path gone_file = root / std::format("{}.json", gone_character);
			const std::filesystem::path gone_broken = root / std::format("{}.broken3.json", gone_character);
			const std::filesystem::path other = root / "notes.txt";
			for (const std::filesystem::path& file : {live_file, gone_file, gone_broken, other})
			{
				touch(file, "{}");
			}
			player_ledger_store store;
			store.open(root);
			store.sweep({});
			store.drain();
			std::error_code probe;
			check(std::filesystem::exists(live_file, probe) && std::filesystem::exists(gone_file, probe) &&
			          std::filesystem::exists(gone_broken, probe),
			      "player ledger: a characters read of no rows beside ledger files deletes nothing");
			std::unordered_map<std::int64_t, std::int64_t> existing{{live_character, 1}};
			store.sweep(std::move(existing));
			store.drain();
			check(std::filesystem::exists(live_file, probe) && !std::filesystem::exists(gone_file, probe) &&
			          !std::filesystem::exists(gone_broken, probe) && std::filesystem::exists(other, probe),
			      "player ledger: the sweep removes only the files of characters that no longer exist");
		}

		// 7. THE TAPS ON A LIVE WORLD: a hit, a kill, an item use and a death, then the logout's close.
		{
			constexpr int field_half = 2;
			constexpr std::int64_t character_id = 979'404;
			constexpr std::uint32_t dummy_guid = creature_guid_base + 979'404;
			constexpr std::uint32_t object_id_floor = 7940;
			constexpr int potion_id = 990'794;
			constexpr int heal_effect_id = 990'795;
			constexpr std::uint64_t potion_guid = 794'001;
			constexpr std::int64_t minted_guid_floor = 795'000;
			constexpr int blow = 5;
			constexpr double now = 10.0;

			self_test_rig rig(world, maps);
			const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
			check(rig.loaded && field.has_value(), "player ledger: the catalogs load and a map has clear ground");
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
			potion.item_name = "self_test_ledger_potion";
			potion.item_type = static_cast<int>(game::item_type::consumable);
			potion.max_stack = 1;
			potion.max_usage = 1;
			potion.effect_ids.front() = heal_effect_id;
			rig.items.self_test_define(potion);

			sim.m_ledger.open(root);
			sim.m_clients.reserve(1);
			sim.m_next_object_id = std::max(sim.m_next_object_id, object_id_floor);
			static_cast<void>(sim.m_item_guids.seed(minted_guid_floor));
			stored_item potion_row;
			potion_row.guid = static_cast<std::int64_t>(potion_guid);
			potion_row.item_id = potion_id;
			potion_row.quantity = 1;
			potion_row.location = static_cast<std::int64_t>(location_inventory);
			client_session* entered = sim.self_test_log_in(character_id, field->identity, centre, {potion_row});
			check(entered != nullptr && sim.m_ledger.is_live(character_id) && entered->ledger_session_id != 0,
			      "player ledger: a world entry starts the character's session");
			if (entered == nullptr || !sim.m_ledger.is_live(character_id))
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
			sim.credit_creature_kill(player, dummy, 0, now);
			sim.handle_use_item(player, net::use_item_request{.guid = potion_guid}, now);
			const int hp = player.current_hp;
			static_cast<void>(sim.apply_health_delta(player, -(hp + blow), struck_by(dummy), nullptr, now,
			                                         damage_delivery::other));

			// The session block after a flush, as the writer folded the taps into it.
			sim.m_ledger.flush_all(ledger_time::now());
			sim.m_ledger.drain();
			const std::optional<ledger_document> flushed = read_ledger(sim.m_ledger.file_of(character_id));
			const bool has_session = flushed.has_value() && flushed->session.has_value();
			const ledger_totals empty;
			const ledger_totals& session = has_session ? flushed->session->counters : empty;
			const std::uint32_t type_key = static_cast<std::uint32_t>(creature_type);
			const std::uint32_t potion_key = static_cast<std::uint32_t>(potion_id);
			const std::uint64_t dealt = static_cast<std::uint64_t>(blow);
			check(has_session && session.stat(ledger_stat::creature_kills) == 1 &&
			          session.row(ledger_table::kills_by_creature, type_key) == 1,
			      "player ledger: the credited kill counts once, in the total and by creature");
			check(session.stat(ledger_stat::damage_dealt_creatures) == dealt &&
			          session.row(ledger_table::damage_to_creature, type_key) == dealt,
			      "player ledger: the HP a blow took off a creature counts, in the total and by creature");
			check(session.row(ledger_table::item_uses, potion_key) == 1,
			      "player ledger: the potion's use counts by item id");
			check(player.dead && session.stat(ledger_stat::deaths_by_creature) == 1 &&
			          session.stat(ledger_stat::deaths_other) == 0 &&
			          session.row(ledger_table::deaths_to_creature, type_key) == 1 &&
			          session.stat(ledger_stat::damage_taken_creatures) == static_cast<std::uint64_t>(hp),
			      "player ledger: the death counts by its killing blow's cause, and the HP lost as taken");

			sim.on_map_left(player, map_change_reason::logout);
			sim.m_ledger.drain();
			const std::optional<ledger_document> file = read_ledger(sim.m_ledger.file_of(character_id));
			check(!sim.m_ledger.is_live(character_id) && file.has_value() && !file->session.has_value() &&
			          file->recent_sessions.size() == 1 &&
			          file->recent_sessions.front().counters.stat(ledger_stat::creature_kills) == 1 &&
			          file->lifetime.stat(ledger_stat::creature_kills) == 1 &&
			          file->lifetime.row(ledger_table::item_uses, potion_key) == 1 &&
			          file->lifetime.stat(ledger_stat::deaths_by_creature) == 1 &&
			          file->lifetime.stat(ledger_stat::sessions) == 1,
			      "player ledger: logout closes the session into recent_sessions with lifetime in the same file");
		}

		return check.ok();
	}

} // namespace hb::server

#endif
