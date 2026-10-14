#include "world_runtime.h"

#include "scripts/entity/attack_modules/spellcasting_module.h"
#include "scripts/all_scripts.h"
#include "scripts/entity_scripts.h"

#include "shared/util/self_test.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>

// HB-0413: the combat modules (physical attack, spellcasting) and creature entity scripts built on them - the cast-first pick, the
// critical's bonus flag, the aim past the target, the wyvern's adjacent swing, every creature script bound to its
// creature, and the neutral unicorn. Debug builds only. Members declared in world_runtime.h.

#ifdef DEF_CLAUDE_TESTING

namespace hb::server
{

	namespace sc = scripts;

	bool world_runtime::self_test_combat_modules(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;

		constexpr int lizard_id = 41;
		constexpr int wyvern_id = 47;
		constexpr int demon_id = 37;
		constexpr int skeleton_id = 11;
		constexpr int orc_mage_id = 12;
		constexpr std::int32_t paralyze_id = 45;
		constexpr std::int32_t energy_strike_id = 21;
		constexpr std::int32_t blizzard_id = 7;
		constexpr std::int32_t chill_wind_id = 29;
		constexpr std::int32_t shock_wave_id = 26;
		constexpr std::int32_t fire_ball_id = 13;
		constexpr std::uint32_t lizard_guid = creature_guid_base + 41'101;
		constexpr std::uint32_t wyvern_guid = creature_guid_base + 41'102;
		constexpr std::uint32_t demon_guid = creature_guid_base + 41'103;
		constexpr std::uint32_t skeleton_guid = creature_guid_base + 41'104;
		constexpr std::uint32_t orc_mage_guid = creature_guid_base + 41'105;
		constexpr std::uint32_t player_id = 4101;
		constexpr std::int64_t player_character = 41'111;
		constexpr int field_half = 8;
		constexpr int row_spacing = 3;
		constexpr int pool_hp = 1000;
		constexpr int ample_mana = 20'000;
		constexpr int fixed_roll = 20;
		constexpr int test_critical_bonus = 10; // the seed's bonus may be 0; a known one proves the flag
		constexpr int cast_roll = 0;
		constexpr int chill_wind_roll = 30; // past blizzard's 25, inside chill wind's 25..49
		constexpr int swing_roll = 99;
		constexpr int odds_samples = 4000;
		constexpr std::uint64_t odds_seed = 413;
		constexpr double odds_tolerance_percent = 4.0;
		constexpr int random_aim_samples = 60;
		constexpr int exact_aim_tiles = 3;
		constexpr int random_aim_tiles = 2;
		constexpr int adjacent_gap = 1;
		constexpr int critical_gap = 2;
		constexpr int cast_gap = 3;
		constexpr int skeleton_critical_reach = 4;
		constexpr int mage_cast_reach = 8;
		constexpr int blizzard_chance = 25;
		constexpr double casts_landed_seconds = 5.0;
		constexpr double never = 1.0e12;
		constexpr double now = 110.0;

		// THE TILE PAST A TARGET: a pure line, the major axis stepping one tile at a time.
		const game::tile_coord origin{10, 10};
		const game::tile_coord east = tile_past(origin, {15, 10}, exact_aim_tiles);
		const game::tile_coord diagonal = tile_past(origin, {13, 13}, random_aim_tiles);
		const game::tile_coord slanted = tile_past(origin, {14, 12}, random_aim_tiles);
		const game::tile_coord shared = tile_past(origin, origin, exact_aim_tiles);
		const game::tile_coord at_target = tile_past(origin, {15, 10}, 0);
		check(east.x == 18 && east.y == 10 && diagonal.x == 15 && diagonal.y == 15 && slanted.x == 16 && slanted.y == 13 &&
		          shared.x == origin.x && shared.y == origin.y && at_target.x == 15 && at_target.y == 10,
		      "combat modules: a tile past the target lies on the line caster -> target (straight, diagonal, slanted; "
		      "none past a shared tile or 0)");

		// THE MODULES' ATTACK LISTS, from the shipped defaults.
		const sc::wyvern_settings wyvern_defaults;
		const sc::attack_list wyvern_list = sc::entity_wyvern(wyvern_defaults).attacks();
		const std::span<const sc::attack_option> wyvern_options = wyvern_list.options();
		const sc::skeleton_settings skeleton_defaults;
		const sc::attack_list skeleton_list = sc::entity_skeleton(skeleton_defaults).attacks();
		const sc::orc_mage_settings mage_defaults;
		const sc::attack_list mage_list = sc::entity_orc_mage(mage_defaults).attacks();
		check(wyvern_options.size() == 4 && wyvern_options[0].kind == sc::attack_kind::swing &&
		          !wyvern_options[0].critical && wyvern_options[0].reach.holds(adjacent_gap) &&
		          !wyvern_options[0].reach.holds(critical_gap) && wyvern_options[1].critical &&
		          wyvern_options[1].critical_bonus && wyvern_options[1].reach.holds(critical_gap) &&
		          !wyvern_options[1].reach.holds(adjacent_gap) && wyvern_options[2].spell_id == blizzard_id &&
		          wyvern_options[2].chance_percent == blizzard_chance &&
		          wyvern_options[2].aim == sc::aim_past_mode::up_to &&
		          wyvern_options[2].aim_past_tiles == random_aim_tiles && wyvern_options[3].spell_id == chill_wind_id &&
		          wyvern_options[3].aim == sc::aim_past_mode::at_target,
		      "combat modules: the wyvern declares a basic swing at 1, a bonus critical at exactly 2, Blizzard (random 0-2 "
		      "past) and Mass Chill Wind at 25% each");
		check(skeleton_list.options().size() == 1 && skeleton_list.options()[0].critical &&
		          !skeleton_list.options()[0].critical_bonus &&
		          skeleton_list.options()[0].reach.holds(skeleton_critical_reach) &&
		          !skeleton_list.options()[0].reach.holds(skeleton_critical_reach + 1) &&
		          mage_list.options().size() == 2 && !mage_list.options()[0].critical &&
		          mage_list.options()[1].spell_id == fire_ball_id && mage_list.options()[1].reach.holds(mage_cast_reach),
		      "combat modules: the skeleton declares one bonus-free critical to 4; the orc mage a basic swing and Fireball "
		      "to 8");

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		const game::map_data* map = field.has_value() ? maps.map_of(field->identity.id) : nullptr;
		const bool ready = rig.loaded && map != nullptr && maps.damage_allowed(field->identity.id) &&
		                   rig.creatures.template_of(lizard_id) != nullptr &&
		                   rig.creatures.template_of(wyvern_id) != nullptr &&
		                   rig.creatures.template_of(demon_id) != nullptr &&
		                   rig.creatures.template_of(skeleton_id) != nullptr &&
		                   rig.creatures.template_of(orc_mage_id) != nullptr;
		check(ready, "combat modules: the catalogs load, the roster creatures exist, a map has clear ground");
		if (!ready)
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		const game::tile_coord centre = field->centre;
		const std::int64_t map_id = field->identity.id;
		sim.m_now_seconds = now;
		sim.m_npcs.reserve(5);
		sim.m_clients.reserve(1); // held by reference below
		const auto spawn = [&](int creature_id, std::uint32_t guid, int row) -> npc&
		{
			const creature_template* tmpl = rig.creatures.template_of(creature_id);
			npc row_npc = self_test_creature(guid, map_id, centre.x, centre.y + row);
			row_npc.creature_id = creature_id;
			row_npc.spawn_x = centre.x;
			row_npc.spawn_y = centre.y + row;
			row_npc.entity.set_faction(game::faction::enemy);
			row_npc.next_attack_time = never;
			row_npc.is_aggressive = true;
			row_npc.aggro_radius = tmpl->sight_range;
			row_npc.attack_radius = tmpl->attack_range;
			row_npc.damage_min = fixed_roll;
			row_npc.damage_max = fixed_roll;
			row_npc.max_mp = ample_mana;
			row_npc.current_mp = ample_mana;
			sim.add_npc(std::move(row_npc), now);
			return *sim.find_npc(guid);
		};
		npc& lizard = spawn(lizard_id, lizard_guid, -2 * row_spacing);
		npc& wyvern = spawn(wyvern_id, wyvern_guid, -row_spacing);
		npc& demon = spawn(demon_id, demon_guid, 0);
		npc& skeleton = spawn(skeleton_id, skeleton_guid, row_spacing);
		npc& mage = spawn(orc_mage_id, orc_mage_guid, 2 * row_spacing);
		client_session& player =
			sim.self_test_enter_player(player_id, player_character, field->identity, centre.x + adjacent_gap, centre.y);
		player.entity.set_faction(game::faction::elvine);
		player.max_hp = pool_hp;
		for (const std::uint32_t guid : {lizard_guid, wyvern_guid, demon_guid, skeleton_guid, orc_mage_guid})
		{
			player.known_ids.push_back(guid);
		}
		check(lizard.scripted && wyvern.scripted && demon.scripted && skeleton.scripted && mage.scripted,
		      "combat modules: the placed roster creatures are built with their scripts");

		// One gate with the player `gap` tiles east of `hunter`, and the swing it was shown.
		std::size_t gate_mark = 0;
		const auto gate = [&](npc& hunter, int gap)
		{
			sim.self_test_place(player, hunter.entity.tile_x() + gap, hunter.entity.tile_y());
			player.current_hp = pool_hp;
			hunter.current_mp = ample_mana;
			hunter.cast_cooldowns.clear();
			take_target(hunter, player_id);
			hunter.next_step_time = 0.0;
			gate_mark = player.conn.queued_bytes().size();
			sim.m_now_seconds = now;
			sim.run_attack_gate(hunter, now);
			std::optional<hb::shared::net::attack_event> swing;
			for (const hb::shared::net::message& sent : self_test_queued_messages(player, gate_mark))
			{
				if (const std::optional<hb::shared::net::attack_event> event =
				        hb::shared::net::attack_event::deserialize(sent))
				{
					swing = event;
				}
			}
			return swing;
		};
		constexpr auto spell_delivery = static_cast<std::uint8_t>(hb::shared::net::attack_delivery::spell);
		const auto is_spell_swing = [](const std::optional<hb::shared::net::attack_event>& swing)
		{
			return swing.has_value() && swing->delivery == spell_delivery && swing->damage == 0;
		};

		// THE CAST-FIRST ODDS (seeded): the lizard at 3 tiles has only its spells in reach - Paralyze 25%, Energy Strike
		// 50%, the rest nothing; at 2 tiles a miss falls to its critical, so it always acts.
		sim.m_forced_attack_roll.reset();
		sim.m_attack_roll.seed(odds_seed);
		const sc::attack_list lizard_attacks = sim.attacks_of(lizard);
		const auto share_of = [&](int gap, std::int32_t spell_id, bool nothing)
		{
			int hits = 0;
			for (int sample = 0; sample < odds_samples; ++sample)
			{
				lizard.current_mp = ample_mana;
				const sc::attack_option* picked = sim.pick_attack(lizard, lizard_attacks, gap, gap).attack;
				const bool match = nothing ? picked == nullptr
				                           : picked != nullptr && picked->kind == sc::attack_kind::spell &&
				                                 picked->spell_id == spell_id;
				hits += match ? 1 : 0;
			}
			return 100.0 * hits / odds_samples;
		};
		const double paralyze_share = share_of(cast_gap, paralyze_id, false);
		const double strike_share = share_of(cast_gap, energy_strike_id, false);
		const double none_share = share_of(cast_gap, 0, true);
		const double none_close = share_of(critical_gap, 0, true);
		const auto near_share = [&](double share, double want) { return std::abs(share - want) <= odds_tolerance_percent; };
		check(near_share(paralyze_share, 25.0) && near_share(strike_share, 50.0) && near_share(none_share, 25.0) &&
		          none_close == 0.0,
		      std::format("combat modules: the lizard casts Paralyze {:.1f}% and Energy Strike {:.1f}% of all attacks and "
		                  "does nothing {:.1f}% at 3 tiles; at 2 a miss is a critical, never nothing ({:.1f}%)",
		                  paralyze_share, strike_share, none_share, none_close));

		// THE WYVERN BY ROLL: adjacent a basic swing, at 2 a critical, at 3 a miss is nothing; the roll picks the spell.
		sim.m_forced_attack_roll = swing_roll;
		const sc::attack_list wyvern_attacks = sim.attacks_of(wyvern);
		const sc::attack_option* adjacent_pick = sim.pick_attack(wyvern, wyvern_attacks, adjacent_gap, adjacent_gap).attack;
		const sc::attack_option* critical_pick = sim.pick_attack(wyvern, wyvern_attacks, critical_gap, critical_gap).attack;
		const sc::attack_option* missed_pick = sim.pick_attack(wyvern, wyvern_attacks, cast_gap, cast_gap).attack;
		sim.m_forced_attack_roll = cast_roll;
		const sc::attack_option* blizzard_pick = sim.pick_attack(wyvern, wyvern_attacks, cast_gap, cast_gap).attack;
		sim.m_forced_attack_roll = chill_wind_roll;
		const sc::attack_option* chill_pick = sim.pick_attack(wyvern, wyvern_attacks, cast_gap, cast_gap).attack;
		check(adjacent_pick != nullptr && adjacent_pick->kind == sc::attack_kind::swing && !adjacent_pick->critical &&
		          critical_pick != nullptr && critical_pick->critical && missed_pick == nullptr &&
		          blizzard_pick != nullptr && blizzard_pick->spell_id == blizzard_id && chill_pick != nullptr &&
		          chill_pick->spell_id == chill_wind_id,
		      "combat modules: the wyvern swings a basic blow adjacent and a critical at 2, a missed cast roll at 3 is "
		      "nothing, and the roll walks Blizzard then Mass Chill Wind");

		// A MISS AT 1 FOR THE ORC MAGE: its basic swing; at 2 the miss is nothing (it has no swing there).
		sim.m_forced_attack_roll = swing_roll;
		const std::optional<hb::shared::net::attack_event> mage_close = gate(mage, adjacent_gap);
		const std::optional<hb::shared::net::attack_event> mage_far = gate(mage, critical_gap);
		check(mage_close.has_value() && mage_close->attack_type == attack_type_basic && !is_spell_swing(mage_close) &&
		          !mage_far.has_value(),
		      "combat modules: the orc mage swings a basic blow up close on a missed cast roll, and does nothing at 2");

		// THE BONUS FLAG: off, a critical keeps its look and a normal blow; on, it adds the flat bonus.
		const int seeded_bonus = sim.m_combat.critical_flat_bonus;
		sim.m_combat.critical_flat_bonus = test_critical_bonus;
		const std::optional<hb::shared::net::attack_event> skeleton_swing = gate(skeleton, critical_gap);
		const int skeleton_landed = pool_hp - player.current_hp;
		const int skeleton_basic =
			sim.creature_outgoing_damage(skeleton, sim.player_defense(player), attack_type_basic, false);
		const std::optional<hb::shared::net::attack_event> wyvern_swing = gate(wyvern, critical_gap);
		const int wyvern_landed = pool_hp - player.current_hp;
		const int wyvern_basic = sim.creature_outgoing_damage(wyvern, sim.player_defense(player), attack_type_basic);
		const std::optional<hb::shared::net::attack_event> wyvern_adjacent = gate(wyvern, adjacent_gap);
		const int adjacent_landed = pool_hp - player.current_hp;
		sim.m_combat.critical_flat_bonus = seeded_bonus;
		check(skeleton_swing.has_value() && skeleton_swing->attack_type == attack_type_critical &&
		          skeleton_landed == skeleton_basic && wyvern_swing.has_value() &&
		          wyvern_swing->attack_type == attack_type_critical &&
		          wyvern_landed == wyvern_basic + test_critical_bonus && wyvern_adjacent.has_value() &&
		          wyvern_adjacent->attack_type == attack_type_basic && adjacent_landed == wyvern_basic,
		      std::format("combat modules: bonus off, the skeleton's critical lands a normal {}; bonus on, the wyvern's "
		                  "lands {} (a basic {} + {}); adjacent it swings a basic {}",
		                  skeleton_landed, wyvern_landed, wyvern_basic, test_critical_bonus, adjacent_landed));

		// THE AIM PAST THE TARGET: the demon's Bloody Shock Wave exactly 3 past; the wyvern's Blizzard a random 0-2.
		sim.m_forced_attack_roll = cast_roll;
		const std::size_t casts_before = sim.m_pending_casts.size();
		const std::optional<hb::shared::net::attack_event> demon_cast = gate(demon, cast_gap);
		const bool demon_went = sim.m_pending_casts.size() == casts_before + 1 && is_spell_swing(demon_cast);
		const bool demon_aimed = demon_went && sim.m_pending_casts.back().spell.id == shock_wave_id &&
		                         sim.m_pending_casts.back().aim_x == player.entity.tile_x() + exact_aim_tiles &&
		                         sim.m_pending_casts.back().aim_y == player.entity.tile_y();
		std::set<int> offsets;
		bool within = true;
		for (int sample = 0; sample < random_aim_samples; ++sample)
		{
			sim.advance_pending_casts(now + casts_landed_seconds); // landed one by one: sixty at once would kill the player
			const std::size_t before = sim.m_pending_casts.size();
			static_cast<void>(gate(wyvern, cast_gap));
			if (sim.m_pending_casts.size() != before + 1)
			{
				within = false;
				break;
			}
			const int offset = sim.m_pending_casts.back().aim_x - player.entity.tile_x();
			within = within && offset >= 0 && offset <= random_aim_tiles;
			offsets.insert(offset);
		}
		sim.advance_pending_casts(now + casts_landed_seconds);
		check(demon_aimed && within && offsets.size() == static_cast<std::size_t>(random_aim_tiles + 1),
		      std::format("combat modules: the demon's Bloody Shock Wave lands exactly {} past the target ({}); the "
		                  "wyvern's Blizzard lands 0 to {} past it ({} different offsets in {} casts)",
		                  exact_aim_tiles, demon_aimed ? "yes" : "no", random_aim_tiles, offsets.size(),
		                  random_aim_samples));
		// A MISSED CAST ROLL WITH NO SWING IN REACH CLOSES IN: the wyvern at 4 (swings reach 2) spends its beat and walks
		// toward its swings; a cast roll that hits holds it there to cast.
		const auto steps_in = [&](npc& hunter, int gap, bool closing_in)
		{
			sim.self_test_place(player, hunter.entity.tile_x() + gap, hunter.entity.tile_y());
			take_target(hunter, player_id);
			hunter.closing_in = closing_in; // a new target clears it, so it is set after
			hunter.path.clear();
			hunter.path_index = 0;
			sim.decide_npc(hunter, *map, now);
			return !hunter.path.empty();
		};
		constexpr int far_gap = 4;
		sim.m_forced_attack_roll = swing_roll;
		const std::optional<hb::shared::net::attack_event> missed_far = gate(wyvern, far_gap);
		const bool spent_beat = wyvern.next_attack_time > now && wyvern.next_attack_time < never;
		const bool closing = wyvern.closing_in && sim.reach_of(wyvern, true) == critical_gap &&
		                     sim.reach_of(wyvern) > far_gap;
		const bool walks = steps_in(wyvern, far_gap, true);
		wyvern.next_attack_time = never;
		const bool holds_to_cast = !steps_in(wyvern, far_gap, false);
		sim.m_forced_attack_roll = cast_roll;
		const std::optional<hb::shared::net::attack_event> cast_far = gate(wyvern, far_gap);
		const bool cast_clears = is_spell_swing(cast_far) && !wyvern.closing_in;
		sim.advance_pending_casts(now + casts_landed_seconds);
		check(!missed_far.has_value() && spent_beat && closing && walks && holds_to_cast && cast_clears,
		      std::format("combat modules: a missed cast roll at {} tiles with no swing in reach spends the beat and "
		                  "closes in to the swings' reach ({}); a cast roll that hits casts from there ({})",
		                  far_gap, walks ? "walks" : "idles", cast_clears ? "casts" : "no cast"));

		// SIGHT ONLY ACQUIRES: the orc mage (sight 6) never takes a target past its sight, takes one at it, and once
		// engaged casts Fire Ball at 8 and keeps the target past a leash shorter than that reach.
		constexpr int mage_far_gap = 8;
		const auto acquires = [&](npc& hunter, int gap)
		{
			hunter.state = npc::ai_state::wander;
			hunter.target_id = 0;
			hunter.leash_pulled = false;
			hunter.path.clear();
			hunter.path_index = 0;
			hunter.next_decision_time = 0.0;
			sim.self_test_place(player, hunter.entity.tile_x() + gap, hunter.entity.tile_y());
			sim.decide_npc(hunter, *map, now);
			return hunter.target_id == player_id;
		};
		const int mage_sight = mage.aggro_radius;
		const bool sees_past = acquires(mage, mage_sight + 1);
		const bool sees_at = acquires(mage, mage_sight);
		sim.m_forced_attack_roll = cast_roll;
		const std::optional<hb::shared::net::attack_event> far_cast = gate(mage, mage_far_gap);
		const bool casts_far = is_spell_swing(far_cast) && sim.reach_of(mage) == mage_cast_reach;
		mage.random_spawn = true; // a tether: its target may be only so far from it
		mage.leash_radius = adjacent_gap + 1;
		take_target(mage, player_id);
		mage.next_decision_time = 0.0;
		sim.self_test_place(player, mage.entity.tile_x() + mage_far_gap, mage.entity.tile_y());
		sim.decide_npc(mage, *map, now);
		const bool keeps_target = mage.target_id == player_id;
		mage.random_spawn = false;
		check(!sees_past && sees_at && casts_far && keeps_target,
		      std::format("combat modules: the orc mage (sight {}) takes no target at {} and one at {}; engaged it casts at "
		                  "{} and does not drop a target within its reach past a leash of {}",
		                  mage_sight, mage_sight + 1, mage_sight, mage_far_gap, adjacent_gap + 1));
		sim.m_forced_attack_roll.reset();
		return check.ok();
	}

	bool world_runtime::self_test_creature_entity_scripts(hb::shared::db::database& world, map_service& maps)
	{
		hb::shared::util::self_test_checks check;

		// Every creature, its script id and whether it is a boss (user 2026-10-08).
		struct creature_entry
		{
			int creature_id = 0;
			sc::entity_script_id script = sc::entity_script_id::none;
			bool boss = false;
			std::string_view name;
		};
		const std::array<creature_entry, 23> creatures = {{
			{.creature_id = 11, .script = sc::entity_script_id::skeleton, .name = "skeleton"},
			{.creature_id = 12, .script = sc::entity_script_id::orc_mage, .name = "orc_mage"},
			{.creature_id = 16, .script = sc::entity_script_id::giant_frog, .name = "giant_frog"},
			{.creature_id = 21, .script = sc::entity_script_id::beholder, .name = "beholder"},
			{.creature_id = 26, .script = sc::entity_script_id::tentocle, .name = "tentocle"},
			{.creature_id = 23, .script = sc::entity_script_id::ogre, .name = "ogre"},
			{.creature_id = 30, .script = sc::entity_script_id::stalker, .name = "stalker"},
			{.creature_id = 36, .script = sc::entity_script_id::ettin, .name = "ettin"},
			{.creature_id = 39, .script = sc::entity_script_id::gargoyle, .name = "gargoyle"},
			{.creature_id = 40, .script = sc::entity_script_id::centaurus, .name = "centaurus"},
			{.creature_id = 43, .script = sc::entity_script_id::minotaur, .name = "minotaur"},
			{.creature_id = 33, .script = sc::entity_script_id::frost, .name = "frost"},
			{.creature_id = 29, .script = sc::entity_script_id::liche, .boss = true, .name = "liche"},
			{.creature_id = 38, .script = sc::entity_script_id::unicorn, .name = "unicorn"},
			{.creature_id = 42, .script = sc::entity_script_id::master_mage_orc, .name = "master_mage_orc"},
			{.creature_id = 37, .script = sc::entity_script_id::demon, .boss = true, .name = "demon"},
			{.creature_id = 44, .script = sc::entity_script_id::nizie, .name = "nizie"},
			{.creature_id = 35, .script = sc::entity_script_id::dragon, .name = "dragon"},
			{.creature_id = 41, .script = sc::entity_script_id::giant_lizard, .name = "giant_lizard"},
			{.creature_id = 45, .script = sc::entity_script_id::hellclaw, .boss = true, .name = "hellclaw"},
			{.creature_id = 46, .script = sc::entity_script_id::tigerworm, .boss = true, .name = "tigerworm"},
			{.creature_id = 47, .script = sc::entity_script_id::wyvern, .boss = true, .name = "wyvern"},
			{.creature_id = 100, .script = sc::entity_script_id::fire_wyvern, .boss = true, .name = "fire_wyvern"},
		}};

		self_test_rig rig(world, maps);
		check(rig.loaded, "creature entity scripts: the catalogs load");
		if (!rig.loaded)
		{
			return check.ok();
		}
		sc::script_registry shipped;
		sc::register_all(shipped);
		shipped.link_spells(rig.spells);
		shipped.link_creatures(rig.creatures);
		std::string wrong;
		for (const creature_entry& entry : creatures)
		{
			const sc::creature_links* links = shipped.links_of(entry.creature_id);
			sc::script_entry* script = shipped.find(entry.script);
			const bool bound = rig.creatures.template_of(entry.creature_id) != nullptr && links != nullptr &&
			                   script != nullptr && links->entity == script && !script->faulted() &&
			                   script->flags().boss_mode == entry.boss;
			if (!bound)
			{
				wrong += std::format(" {}", entry.name);
			}
		}
		check(wrong.empty() && shipped.link_faults().empty(),
		      std::format("creature entity scripts: each of the {} creatures runs its own entity script with no fault, and "
		                  "boss_mode is set for the six bosses alone (wrong:{})",
		                  creatures.size(), wrong.empty() ? " none" : wrong));
		return check.ok();
	}

	bool world_runtime::self_test_unicorn(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;

		constexpr int unicorn_id = 38;
		constexpr int skeleton_id = 11;
		constexpr std::uint32_t unicorn_guid = creature_guid_base + 41'201;
		constexpr std::uint32_t control_guid = creature_guid_base + 41'202;
		constexpr std::uint32_t attacker_guid = creature_guid_base + 41'203;
		constexpr std::uint32_t player_id = 4121;
		constexpr std::int64_t player_character = 41'211;
		constexpr int field_half = 8;
		constexpr int row_spacing = 4;
		constexpr int near_gap = 3;
		constexpr int pool_hp = 1000;
		constexpr int struck_blow = 1;
		constexpr int sight = 7;
		constexpr int chase = 12;
		constexpr double never = 1.0e12;
		constexpr double now = 120.0;

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		const game::map_data* map = field.has_value() ? maps.map_of(field->identity.id) : nullptr;
		const bool ready = rig.loaded && map != nullptr && rig.creatures.template_of(unicorn_id) != nullptr &&
		                   rig.creatures.template_of(skeleton_id) != nullptr && maps.damage_allowed(field->identity.id);
		check(ready, "unicorn: the catalogs load, the unicorn exists, a map has clear ground");
		if (!ready)
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		const game::tile_coord centre = field->centre;
		const std::int64_t map_id = field->identity.id;
		sim.m_now_seconds = now;
		sim.m_npcs.reserve(3);
		sim.m_clients.reserve(1); // held by reference below
		const auto spawn = [&](int creature_id, std::uint32_t guid, int row) -> npc&
		{
			npc row_npc = self_test_creature(guid, map_id, centre.x, centre.y + row);
			row_npc.creature_id = creature_id;
			row_npc.spawn_x = centre.x;
			row_npc.spawn_y = centre.y + row;
			row_npc.entity.set_faction(game::faction::enemy);
			row_npc.next_attack_time = never;
			row_npc.is_aggressive = true;
			row_npc.wander_radius = sight;
			row_npc.aggro_radius = sight;
			row_npc.leash_radius = chase;
			row_npc.max_hp = pool_hp;
			row_npc.current_hp = pool_hp;
			sim.add_npc(std::move(row_npc), now);
			return *sim.find_npc(guid);
		};
		npc& unicorn = spawn(unicorn_id, unicorn_guid, 0);
		npc& control = spawn(skeleton_id, control_guid, 2 * row_spacing);
		npc& attacker = spawn(skeleton_id, attacker_guid, -row_spacing);
		client_session& player =
			sim.self_test_enter_player(player_id, player_character, field->identity, centre.x + near_gap, centre.y);
		player.entity.set_faction(game::faction::elvine);
		player.max_hp = pool_hp;
		// Another skeleton's row only strikes the unicorn: it is no hunter in this test.
		attacker.is_aggressive = false;
		attacker.wander_radius = 0;
		check(unicorn.scripted, "unicorn: a placed unicorn is built with its script");

		// A decision beat with the player in sight: the target it ends with.
		const auto decide = [&](npc& creature)
		{
			creature.state = npc::ai_state::wander;
			creature.target_id = 0;
			creature.leash_pulled = false;
			creature.path.clear();
			creature.path_index = 0;
			creature.next_decision_time = 0.0;
			sim.self_test_place(player, creature.entity.tile_x() + near_gap, creature.entity.tile_y());
			sim.decide_npc(creature, *map, now);
			return creature.target_id;
		};

		// NEUTRAL: an ordinary aggressive monster takes the player in sight; the unicorn takes nothing, beat after beat.
		const std::uint32_t control_target = decide(control);
		bool ignores = true;
		for (int beat = 0; beat < 5; ++beat)
		{
			ignores = ignores && decide(unicorn) == 0;
		}
		check(control_target == player_id && ignores,
		      "unicorn: an aggressive monster takes the player in sight, the unicorn takes no target beat after beat");

		// STRUCK BY A PLAYER: it turns on the player.
		unicorn.state = npc::ai_state::wander;
		unicorn.target_id = 0;
		static_cast<void>(sim.apply_health_delta(unicorn, -struck_blow, struck_by(player), nullptr, now,
		                                         damage_delivery::melee));
		const bool turned_on_player = unicorn.target_id == player_id;

		// THE FIGHT ENDS (the target dropped, as a disengage leaves it): neutral again with the player still in sight.
		const bool neutral_again = decide(unicorn) == 0;

		// STRUCK BY A CREATURE: it turns on that creature, not on the player in sight.
		unicorn.state = npc::ai_state::wander;
		unicorn.target_id = 0;
		static_cast<void>(sim.apply_health_delta(unicorn, -struck_blow, struck_by(attacker), nullptr, now,
		                                         damage_delivery::melee));
		const bool turned_on_creature = unicorn.target_id == attacker_guid;
		const bool neutral_after = decide(unicorn) == 0;
		check(turned_on_player && neutral_again && turned_on_creature && neutral_after,
		      std::format("unicorn: struck by a player it fights back ({}), struck by a creature it fights that one ({}), "
		                  "and each time it is neutral again once the fight ends ({} / {})",
		                  turned_on_player ? "yes" : "no", turned_on_creature ? "yes" : "no",
		                  neutral_again ? "yes" : "no", neutral_after ? "yes" : "no"));
		return check.ok();
	}

} // namespace hb::server

#endif // DEF_CLAUDE_TESTING
