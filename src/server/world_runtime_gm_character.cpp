#include "world_runtime.h"

#include "persistence_player.h"

#include "shared/util/log.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

// The world runtime's GM character commands (HB-0732): level, stats and the spell book, set directly. They never
// run the player's learn, level-up or allocation paths. Members declared in world_runtime.h. World thread only.

namespace hb::server
{

	std::optional<world_runtime::gm_level_outcome> world_runtime::gm_set_level(std::int64_t character_id,
	                                                                           std::int64_t level)
	{
		client_session* session = find_session_by_character(character_id);
		if (session == nullptr)
		{
			return std::nullopt;
		}
		const int ceiling = level_ceiling_of(*session);
		gm_level_outcome outcome;
		outcome.capped = level > ceiling;
		outcome.level = static_cast<int>(std::clamp<std::int64_t>(level, gm_min_level, ceiling));
		session->stats.level = outcome.level;
		session->experience = 0;
		// The build stays when the new level's points still cover it; else it goes back to the base (the entry rule).
		const int earned = earned_stat_points(outcome.level, m_leveling.points_per_level);
		outcome.stats_reset = allocated_stat_points(session->stats) > earned;
		if (outcome.stats_reset)
		{
			for (int* stat : primary_stat_fields(session->stats))
			{
				*stat = hb::shared::net::character_stat_base;
			}
		}
		session->unspent_stat_points = earned - allocated_stat_points(session->stats);
		refresh_max_pools_no_heal(*session);
		m_held.raise(session->stats);
		write_unit unit = atomic_unit(unit_gm_level);
		unit.ops.push_back(character_row_update(character_id, {{"level", static_cast<std::int64_t>(outcome.level)},
		                                                       {"experience", std::int64_t{0}}}));
		unit.ops.push_back(stats_statement(*session));
		enqueue_player_unit(character_id, std::move(unit));
		send_experience(*session);
		send_stats_updated(*session);
		log::info("gm: character {} ('{}') set to level {} (asked {}{})", character_id, session->name, outcome.level,
		          level, outcome.stats_reset ? ", stats reset" : "");
		return outcome;
	}

	std::optional<world_runtime::gm_stats_outcome> world_runtime::gm_set_stats(
		std::int64_t character_id, const std::array<std::int64_t, hb::shared::game::primary_stat_count>& stats)
	{
		client_session* session = find_session_by_character(character_id);
		if (session == nullptr)
		{
			return std::nullopt;
		}
		gm_stats_outcome outcome;
		std::int64_t sum = 0;
		for (std::size_t at = 0; at < stats.size(); ++at)
		{
			if (stats[at] < hb::shared::net::character_stat_base || stats[at] > m_combat.stat_cap_per)
			{
				outcome.out_of_range = at;
				return outcome;
			}
			sum += stats[at];
		}
		const int points_per_level = m_leveling.points_per_level;
		outcome.spent = static_cast<int>(sum) - stat_base_total;
		outcome.earned = earned_stat_points(session->stats.level, points_per_level);
		if (outcome.spent > outcome.earned)
		{
			// A curve granting no points names the cap, which cannot afford the build either.
			outcome.level_needed = m_levels.max_level();
			if (points_per_level > 0)
			{
				// the lowest level whose points cover the build: a ceiling division of what creation leaves
				const int beyond_creation = outcome.spent - hb::shared::net::character_creation_points;
				const int levels_gained = (beyond_creation + points_per_level - 1) / points_per_level;
				outcome.level_needed = gm_min_level + levels_gained;
			}
			return outcome;
		}
		const std::array<int*, hb::shared::game::primary_stat_count> fields = primary_stat_fields(session->stats);
		for (std::size_t at = 0; at < fields.size(); ++at)
		{
			*fields[at] = static_cast<int>(stats[at]);
		}
		session->unspent_stat_points = outcome.earned - outcome.spent;
		refresh_max_pools_no_heal(*session);
		m_held.raise(session->stats);
		write_unit unit = atomic_unit(unit_gm_stats);
		unit.ops.push_back(stats_statement(*session));
		enqueue_player_unit(character_id, std::move(unit));
		send_stats_updated(*session);
		outcome.applied = true;
		log::info("gm: character {} ('{}') stats set, {} of {} point(s) spent", character_id, session->name,
		          outcome.spent, outcome.earned);
		return outcome;
	}

	std::optional<world_runtime::gm_reset_outcome> world_runtime::gm_reset(std::int64_t character_id, gm_reset_kind kind)
	{
		client_session* session = find_session_by_character(character_id);
		if (session == nullptr)
		{
			return std::nullopt;
		}
		gm_reset_outcome outcome;
		if (kind == gm_reset_kind::mastery)
		{
			write_unit unit = atomic_unit(unit_gm_reset_mastery);
			for (hb::shared::net::character_mastery_entry& held : session->masteries)
			{
				held.mastery = 0;
				held.progress = 0;
				unit.ops.push_back(mastery_row_overwrite(character_id, held.mastery_id, 0, 0));
			}
			session->masteries_unsaved.clear(); // the overwrites carry every row
			enqueue_player_unit(character_id, std::move(unit));
			send_character_masteries(*session);
			invalidate_combat_profile(*session);
			log::info("gm: character {} ('{}') masteries reset", character_id, session->name);
			return outcome;
		}
		if (kind == gm_reset_kind::profession)
		{
			if (learned_profession(*session, hb::shared::game::profession_alchemy_id) != nullptr)
			{
				interrupt_brewing(*session); // the brew in hand ends with the profession
			}
			write_unit unit = atomic_unit(unit_gm_reset_profession);
			for (const hb::shared::net::profession_skill_entry& held : session->professions)
			{
				unit.ops.push_back(profession_row_remove(character_id, held.profession_id));
			}
			session->professions.clear();
			session->professions_unsaved.clear(); // the rows go: no progress update after them
			enqueue_player_unit(character_id, std::move(unit));
			send_profession_skills(*session);
			log::info("gm: character {} ('{}') professions reset", character_id, session->name);
			return outcome;
		}
		// stat and level: the build goes back to the base and every point the level earns is unspent
		write_unit unit = atomic_unit(kind == gm_reset_kind::level ? unit_gm_level : unit_gm_stats);
		if (kind == gm_reset_kind::level)
		{
			session->stats.level = gm_min_level;
			session->experience = 0;
			unit.ops.push_back(character_row_update(character_id, {{"level", static_cast<std::int64_t>(gm_min_level)},
			                                                       {"experience", std::int64_t{0}}}));
		}
		for (int* stat : primary_stat_fields(session->stats))
		{
			*stat = hb::shared::net::character_stat_base;
		}
		session->unspent_stat_points = earned_stat_points(session->stats.level, m_leveling.points_per_level);
		outcome.points = session->unspent_stat_points;
		refresh_max_pools_no_heal(*session);
		m_held.raise(session->stats);
		unit.ops.push_back(stats_statement(*session));
		enqueue_player_unit(character_id, std::move(unit));
		if (kind == gm_reset_kind::level)
		{
			send_experience(*session);
		}
		send_stats_updated(*session);
		log::info("gm: character {} ('{}') {} reset, {} point(s) unspent", character_id, session->name,
		          kind == gm_reset_kind::level ? "level" : "stat", outcome.points);
		return outcome;
	}

	const spell_definition* world_runtime::spell_by_ref(std::string_view text) const
	{
		int id = 0;
		const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), id);
		if (error == std::errc{} && end == text.data() + text.size())
		{
			return m_spells.definition_of(id);
		}
		// internal names are lowercase only, so a name typed in any case finds its spell
		std::string lowered(text);
		std::ranges::transform(lowered, lowered.begin(),
		                       [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
		return m_spells.definition_of_name(lowered);
	}

	std::optional<std::int64_t> world_runtime::profession_id_by_ref(std::string_view text) const
	{
		std::int64_t id = 0;
		const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), id);
		if (error == std::errc{} && end == text.data() + text.size())
		{
			return profession_of(id) != nullptr ? std::optional<std::int64_t>(id) : std::nullopt;
		}
		const auto found = std::ranges::find_if(m_profession_roster, [text](const profession_definition& row)
		{
			return std::ranges::equal(text, row.internal_name, [](char left, char right)
			{
				return std::tolower(static_cast<unsigned char>(left)) == std::tolower(static_cast<unsigned char>(right));
			});
		});
		return found != m_profession_roster.end() ? std::optional<std::int64_t>(found->id) : std::nullopt;
	}

	std::optional<world_runtime::gm_profession_outcome> world_runtime::gm_set_profession_skill(
		std::int64_t character_id, std::int64_t profession_id, std::int64_t level)
	{
		namespace game = hb::shared::game;
		client_session* session = find_session_by_character(character_id);
		const profession_definition* definition = profession_of(profession_id);
		if (session == nullptr || definition == nullptr)
		{
			return std::nullopt;
		}
		gm_profession_outcome outcome;
		outcome.internal_name = definition->internal_name;
		outcome.skill = static_cast<int>(std::clamp<std::int64_t>(level, game::profession_skill_start, definition->skill_max));
		outcome.capped = outcome.skill != level;
		write_unit unit = atomic_unit(unit_gm_set_profession);
		hb::shared::net::profession_skill_entry* held = learned_profession(*session, definition->id);
		outcome.learned = held == nullptr;
		if (definition->id == hb::shared::game::profession_alchemy_id)
		{
			interrupt_brewing(*session); // the brew in hand ends with the skill change, as a reset's does
		}
		if (outcome.learned)
		{
			const std::vector<std::int64_t> recipes_before = session->known_recipe_ids;
			unit.ops.push_back(profession_row_insert(character_id, definition->id, outcome.skill, 0,
			                                         hb::shared::util::to_db(hb::shared::util::now_unix_seconds())));
			static_cast<void>(record_missing_starters(*session, definition->id, unit));
			const auto at = std::ranges::upper_bound(session->professions, std::int64_t{definition->id}, {},
			                                         [](const hb::shared::net::profession_skill_entry& entry)
			                                         { return std::int64_t{entry.profession_id}; });
			held = &*session->professions.insert(at, hb::shared::net::profession_skill_entry{.profession_id = definition->id});
			// a refused unit takes the learn and its starters back out of memory (HB-0845)
			undo_learning_on_refusal(unit, character_id,
			                         learned_undo{.professions = {definition->id},
			                                      .recipes = recipes_added_since(recipes_before, *session)});
		}
		else
		{
			unit.ops.push_back(profession_row_update(character_id, definition->id, outcome.skill, 0));
			// a refused unit restores the skill and progress the database kept, and the owner is told; only while the
			// held values are still the ones written here (a gain since is kept)
			world_runtime* const runtime = this;
			constexpr std::uint32_t written_progress = 0;
			unit.on_refused = [runtime, character_id, profession = definition->id, skill = held->skill,
			                   progress = held->progress, written = static_cast<std::uint16_t>(outcome.skill)]()
			{
				client_session* now = runtime->find_session_by_character(character_id);
				hb::shared::net::profession_skill_entry* kept =
					now != nullptr ? learned_profession(*now, profession) : nullptr;
				if (kept == nullptr)
				{
					return; // offline, or unlearned since: the next load reads what the database kept
				}
				if (kept->skill != written || kept->progress != written_progress)
				{
					log::warning("gm: character {} profession {} moved after /setskill; a refused save leaves skill {}",
					             character_id, profession, kept->skill);
					return;
				}
				kept->skill = skill;
				kept->progress = progress;
				runtime->send_profession_skills(*now);
			};
		}
		held->skill = static_cast<std::uint16_t>(outcome.skill);
		held->progress = 0;
		session->professions_unsaved.erase(definition->id); // the row carries the skill and its progress
		enqueue_player_unit(character_id, std::move(unit));
		send_profession_skills(*session);
		if (outcome.learned && profession_has_private_recipes(definition->id))
		{
			send_known_recipes(*session, definition->id, hb::shared::net::recipe_learned_how::starter, 0);
		}
		log::info("gm: character {} ('{}') profession '{}' set to skill {}{}", character_id, session->name,
		          definition->internal_name, outcome.skill, outcome.learned ? " (learned)" : "");
		return outcome;
	}

	std::optional<world_runtime::gm_goto_outcome> world_runtime::gm_goto(
		std::int64_t character_id, std::int64_t map_id, std::optional<std::pair<int, int>> tile)
	{
		client_session* session = find_session_by_character(character_id);
		if (session == nullptr)
		{
			return std::nullopt;
		}
		gm_goto_outcome outcome;
		outcome.map_id = map_id;
		const hb::shared::game::map_data* map = m_maps.map_of(map_id);
		if (map == nullptr)
		{
			return outcome; // inactive or not loaded: nothing moves
		}
		bool warped = false;
		if (tile.has_value() && map->is_passable(tile->first, tile->second) &&
		    !tile_occupied(map_id, tile->first, tile->second, session->entity.id()))
		{
			warped = perform_warp(*session,
			                      map_teleport{.dest_map_id = map_id, .dest_x = tile->first, .dest_y = tile->second},
			                      warp_landing::exact, warp_gate::gm);
		}
		if (!warped)
		{
			// no tile asked, or it is not free: the map's start point, sliding to the nearest free tile
			warped = perform_warp(*session,
			                      map_teleport{.dest_map_id = map_id,
			                                   .dest_x = hb::shared::game::position_use_initial_point,
			                                   .dest_y = hb::shared::game::position_use_initial_point},
			                      warp_landing::nearest_free, warp_gate::gm);
			outcome.fallback = warped && tile.has_value();
		}
		outcome.placed = warped;
		if (warped)
		{
			session->teleport_pending = false; // a portal step that was still sliding is void (as handle_gm_teleport)
		}
		outcome.x = session->entity.tile_x();
		outcome.y = session->entity.tile_y();
		if (warped)
		{
			log::info("gm: character {} ('{}') moved to {} ({}, {}){}", character_id, session->name,
			          m_maps.label_of(map_id), outcome.x, outcome.y, outcome.fallback ? " (fallback)" : "");
		}
		return outcome;
	}

	void world_runtime::teach_spells(client_session& session, std::span<const spell_definition* const> spells)
	{
		if (spells.empty())
		{
			return;
		}
		write_unit unit = atomic_unit(unit_gm_spell_learn);
		for (const spell_definition* spell : spells)
		{
			unit.ops.push_back(spell_row_insert(session.account_id, session.character_id, spell->id));
		}
		// a refused unit takes the spells back out of the book and tells the client (HB-0845)
		learned_undo taught;
		for (const spell_definition* spell : spells)
		{
			taught.spells.push_back(spell->id);
		}
		undo_learning_on_refusal(unit, session.character_id, std::move(taught));
		enqueue_player_unit(session.character_id, std::move(unit));
		for (const spell_definition* spell : spells)
		{
			session.known_spells.push_back(spell->id);
			hb::shared::net::spell_learned learned;
			learned.spell_id = static_cast<std::uint16_t>(spell->id);
			learned.result = static_cast<std::uint8_t>(hb::shared::game::spell_learn_result::learned);
			session.conn.queue_message(learned.serialize());
			log::info("gm: character {} ('{}') taught '{}'", session.character_id, session.name, spell->spell_name);
		}
	}

	std::optional<hb::shared::game::spell_learn_result> world_runtime::gm_learn_spell(std::int64_t character_id,
	                                                                                   const spell_definition& spell,
	                                                                                   bool force)
	{
		using hb::shared::game::spell_learn_result;
		client_session* session = find_session_by_character(character_id);
		if (session == nullptr)
		{
			return std::nullopt;
		}
		if (!spell.learnable)
		{
			return spell_learn_result::not_available;
		}
		if (knows_spell(*session, spell.id))
		{
			return spell_learn_result::already_known;
		}
		// The shop's `<`, so a GM learn and the cast gate agree on what meeting a number means.
		if (!force && session->stats.intelligence < spell.required_int)
		{
			return spell_learn_result::int_too_low;
		}
		if (!force && session->stats.spirit < spell.required_spirit)
		{
			return spell_learn_result::spirit_too_low;
		}
		const std::array one = {&spell};
		teach_spells(*session, one);
		return spell_learn_result::learned;
	}

	std::optional<int> world_runtime::gm_learn_all_spells(std::int64_t character_id, bool force)
	{
		client_session* session = find_session_by_character(character_id);
		if (session == nullptr)
		{
			return std::nullopt;
		}
		std::vector<const spell_definition*> taught;
		for (const auto& [id, spell] : m_spells.definitions())
		{
			const bool meets = session->stats.intelligence >= spell.required_int &&
			                   session->stats.spirit >= spell.required_spirit;
			if (spell.learnable && !knows_spell(*session, id) && (force || meets))
			{
				taught.push_back(&spell);
			}
		}
		std::ranges::sort(taught, {}, &spell_definition::id);
		teach_spells(*session, taught);
		return static_cast<int>(taught.size());
	}

	std::optional<bool> world_runtime::gm_forget_spell(std::int64_t character_id, int spell_id)
	{
		client_session* session = find_session_by_character(character_id);
		if (session == nullptr)
		{
			return std::nullopt;
		}
		const auto found = std::ranges::find(session->known_spells, spell_id);
		if (found == session->known_spells.end())
		{
			return false;
		}
		const std::array<int, 1> one{spell_id};
		forget_spells(*session, one);
		return true;
	}

	std::optional<int> world_runtime::gm_forget_all_spells(std::int64_t character_id)
	{
		client_session* session = find_session_by_character(character_id);
		if (session == nullptr)
		{
			return std::nullopt;
		}
		if (session->known_spells.empty())
		{
			return 0;
		}
		const std::vector<int> all = session->known_spells;
		forget_spells(*session, all);
		return static_cast<int>(all.size());
	}

	void world_runtime::forget_spells(client_session& session, std::span<const int> spell_ids)
	{
		write_unit unit = atomic_unit(unit_gm_spell_forget);
		hb::shared::net::spell_forgotten forgotten;
		for (const int spell_id : spell_ids)
		{
			std::erase(session.known_spells, spell_id);
			unit.ops.push_back(spell_row_remove(session.character_id, spell_id));
			forgotten.spell_ids.push_back(static_cast<std::uint16_t>(spell_id));
		}
		// a refused unit gives the spells back to the book, one spell_learned each, since the rows stayed
		world_runtime* const runtime = this;
		unit.on_refused = [runtime, character_id = session.character_id,
		                   restored = std::vector<int>(spell_ids.begin(), spell_ids.end())]()
		{
			client_session* now = runtime->find_session_by_character(character_id);
			if (now == nullptr)
			{
				return; // offline: the next load reads the book the database kept
			}
			for (const int spell_id : restored)
			{
				if (std::ranges::find(now->known_spells, spell_id) != now->known_spells.end())
				{
					continue;
				}
				now->known_spells.push_back(spell_id);
				hb::shared::net::spell_learned learned;
				learned.spell_id = static_cast<std::uint16_t>(spell_id);
				learned.result = static_cast<std::uint8_t>(hb::shared::game::spell_learn_result::learned);
				now->conn.queue_message(learned.serialize());
			}
		};
		enqueue_player_unit(session.character_id, std::move(unit));
		// A cast of a forgotten spell ends first, so the client never holds an arm for one it no longer knows; a worn
		// grant keeps it.
		if (std::ranges::find(spell_ids, session.cast_spell_id) != spell_ids.end() &&
		    !has_spell(session, session.cast_spell_id))
		{
			cancel_cast(session, hb::shared::net::notice_code::spell_not_known, m_now_seconds);
		}
		session.conn.queue_message(forgotten.serialize());
		log::info("gm: character {} ('{}') forgot {} spell(s)", session.character_id, session.name, spell_ids.size());
	}

#ifdef DEF_CLAUDE_TESTING
	bool world_runtime::is_bot_character(std::int64_t character_id) const
	{
		const client_session* session = find_session_by_character(character_id);
		return session != nullptr && session->bot;
	}
#endif

} // namespace hb::server
