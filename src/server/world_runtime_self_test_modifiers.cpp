#include "world_runtime.h"

#include "scripts/entity_modifiers.h"
#include "scripts/script_settings.h"

#include "shared/util/log.h"
#include "shared/util/self_test.h"
#include "shared/util/units.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

// HB-0406: the six creature modifiers' self-test - each one's effect on its hook, the spawn split, the creatures that
// never take one, the status call and the death blast on the real world. Debug builds only. Declared in
// world_runtime.h.

#ifdef DEF_CLAUDE_TESTING

namespace hb::server
{

	// A script_world that answers fixed rolls and records what a modifier asked of it.
	class modifier_test_world final : public scripts::script_world
	{
	public:
		struct status_call
		{
			std::uint32_t target_id = 0;
			std::string name;
			int magnitude = 0;
			int duration_ms = 0;
			std::uint32_t source_id = 0;
		};
		struct aura_call
		{
			std::uint32_t target_id = 0;
			std::string name;
		};
		struct subtitle_call
		{
			std::string key;
			std::optional<scripts::subtitle_colour> colour;
		};

		void set_between(int value) { m_between = value; }
		[[nodiscard]] const std::vector<status_call>& statuses() const { return m_statuses; }
		[[nodiscard]] const std::vector<aura_call>& auras() const { return m_auras; }
		[[nodiscard]] const std::vector<subtitle_call>& subtitles() const { return m_subtitles; }
		[[nodiscard]] int last_percent() const { return m_last_percent; }
		[[nodiscard]] int last_low() const { return m_last_low; }
		[[nodiscard]] int last_high() const { return m_last_high; }

		[[nodiscard]] bool roll_percent(int percent) override
		{
			m_last_percent = percent;
			return true;
		}
		[[nodiscard]] int roll_between(int low, int high) override
		{
			m_last_low = low;
			m_last_high = high;
			return m_between;
		}
		[[nodiscard]] std::optional<int> distance_tiles(std::uint32_t, std::uint32_t) const override { return std::nullopt; }
		[[nodiscard]] std::optional<std::uint32_t> weakest_prey(std::uint32_t, scripts::prey_scope) override
		{
			return std::nullopt;
		}
		[[nodiscard]] std::optional<std::uint32_t> nearest_prey(std::uint32_t, scripts::prey_scope) override
		{
			return std::nullopt;
		}
		[[nodiscard]] bool is_player(std::uint32_t) const override { return false; }
		[[nodiscard]] bool can_cast(std::uint32_t, std::int32_t) const override { return false; }
		[[nodiscard]] bool set_status_effect(std::uint32_t target_id, std::string_view status_name, int magnitude,
		                                     int duration_ms, std::uint32_t source_id) override
		{
			m_statuses.push_back({target_id, std::string(status_name), magnitude, duration_ms, source_id});
			return true;
		}
		[[nodiscard]] bool set_aura(std::uint32_t target_id, std::string_view aura_name) override
		{
			m_auras.push_back({target_id, std::string(aura_name)});
			return true;
		}
		bool clear_aura(std::uint32_t, std::string_view) override { return false; }
		bool clear_status_effect(std::uint32_t, std::string_view) override { return false; }

	private:
		[[nodiscard]] double now_seconds() const override { return 0.0; }
		void set_subtitle(std::uint32_t, const scripts::script_entry&, std::string_view key,
		                  std::optional<scripts::subtitle_colour> colour) override
		{
			m_subtitles.push_back({std::string(key), colour});
		}
		void clear_subtitle(std::uint32_t, const scripts::script_entry&) override {}
		void tell_player(std::uint32_t, const scripts::script_entry&, std::string_view) override {}
		void tell_everyone(const scripts::script_entry&, std::string_view) override {}

		int m_between = 0;
		int m_last_percent = -1;
		int m_last_low = -1;
		int m_last_high = -1;
		std::vector<status_call> m_statuses;
		std::vector<aura_call> m_auras;
		std::vector<subtitle_call> m_subtitles;
	};

	bool world_runtime::self_test_entity_modifiers(hb::shared::db::database& world, map_service& maps)
	{
		namespace sc = scripts;
		hb::shared::util::self_test_checks check;

		constexpr int field_half = 3;
		constexpr int orc_id = 6;
		constexpr int rabbit_id = 2;
		constexpr int cat_id = 3;
		constexpr int guard_aresden_id = 56;
		constexpr int guard_elvine_id = 57;
		constexpr int guard_neutral_id = 58;
		constexpr std::size_t modifier_count = 6;
		constexpr std::uint32_t self_ucid = creature_ucid_base + 40'601;
		constexpr std::uint32_t attacker_id = 77;
		constexpr std::uint32_t victim_id = 88;
		constexpr int rolled_absorb = 50;
		constexpr int melee_damage = 10;
		constexpr int big_damage = 100;
		constexpr int tiny_damage = 1;
		constexpr std::uint64_t base_experience = 100;
		constexpr std::int32_t other_spell = 18;
		constexpr int modifier_chance = 50;
		constexpr int seeded_spawns = 60'000;
		constexpr int exempt_picks = 2'000;
		constexpr double share_tolerance = 0.01;
		constexpr double whole = 1.0;
		constexpr double modifier_share = 1.0 / 12.0; // half the spawns, split six ways
		constexpr std::uint64_t seed = 406;
		constexpr std::size_t min_eligible_types = 40;
		constexpr double now = 50.0;
		constexpr int poison_duration = 10'000;
		constexpr int venomous_magnitude = 2;
		constexpr int poisonous_magnitude = 2;
		constexpr int percent_hundred = 100;

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		const creature_template* orc = rig.loaded ? rig.creatures.template_of(orc_id) : nullptr;
		check(rig.loaded && field.has_value() && orc != nullptr,
		      "entity modifiers: the catalogs load, a map has clear ground and the orc exists");
		if (!rig.loaded || !field.has_value() || orc == nullptr)
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;

		// --- the six, registered: ids, names, a subtitle text each in the default file ---
		sc::script_registry registry;
		sc::register_entity_modifiers(registry);
		const std::array<std::pair<sc::entity_modifier_id, std::string_view>, modifier_count> expected = {{
			{sc::entity_modifier_id::berserk, "Berserk"},
			{sc::entity_modifier_id::warded, "Warded"},
			{sc::entity_modifier_id::armored, "Armored"},
			{sc::entity_modifier_id::poisonous, "Poisonous"},
			{sc::entity_modifier_id::venomous, "Venomous"},
			{sc::entity_modifier_id::explosive, "Explosive"},
		}};
		bool texts_ship = registry.entries().size() == modifier_count;
		for (const auto& [id, label] : expected)
		{
			sc::script_entry* entry = registry.find(id);
			if (entry == nullptr)
			{
				texts_ship = false;
				continue;
			}
			const nlohmann::json shipped =
				nlohmann::json::parse(sc::script_settings_files::default_file_text(*entry), nullptr, true, true);
			std::string fault;
			const bool reads = entry->read_settings(shipped, fault);
			const std::string expected_aura = id == sc::entity_modifier_id::poisonous
			                                      ? std::string(sc::poisonous_settings::default_aura)
			                                      : (id == sc::entity_modifier_id::berserk
			                                             ? std::string(sc::berserk_settings::default_aura)
			                                             : std::string());
			// HB-0433: berserk authors no subtitle (the client names it from the status), so it ships no text.
			const std::string subtitle_key(sc::modifier_subtitle_key);
			const bool has_subtitle = shipped.contains("localization") && shipped.at("localization").contains("enUS") &&
			                          shipped.at("localization").at("enUS").contains(subtitle_key);
			const bool subtitle_right =
				id == sc::entity_modifier_id::berserk
					? !has_subtitle
					: has_subtitle && shipped.at("localization").at("enUS").at(subtitle_key) == std::string(label);
			texts_ship = texts_ship && reads && shipped.contains("weight") && shipped.contains("aura") &&
			             shipped.at("aura") == expected_aura && subtitle_right;
		}
		check(texts_ship, "entity modifiers: six registered, each default file holds its weight, its aura (only "
		                  "poisonous names one) and its subtitle text (none for berserk), and reads back clean");

		// --- each modifier's hooks, fired on a fake world ---
		sc::script_cost cost;
		const npc self = self_test_creature(self_ucid, field->identity.id, field->centre.x, field->centre.y);
		const sc::creature_view view(self, orc);
		modifier_test_world fake;
		const sc::hook_context context(fake, now, view);
		const auto table_of = [&](sc::entity_modifier_id id)
		{
			sc::hook_table table(cost);
			const bool built = table.add_instance(*registry.find(id), sc::instance_key{.durable_id = self_ucid}, nullptr);
			check(built, "entity modifiers: an instance builds");
			return table;
		};
		const auto spawn_it = [&](sc::hook_table& table)
		{
			sc::hook_creature_after_spawn hook{.context = context, .cause = sc::spawn_cause::respawn};
			static_cast<void>(table.fire(hook));
		};
		const auto struck = [&](sc::hook_table& table, sc::delivery_kind delivery, int damage)
		{
			int edited = damage;
			sc::hook_creature_on_hit hook{.context = context,
			                              .attacker_id = attacker_id,
			                              .delivery = delivery,
			                              .hp_before = big_damage,
			                              .base_damage = damage,
			                              .damage = edited};
			static_cast<void>(table.fire(hook));
			return edited;
		};
		const auto strikes = [&](sc::hook_table& table, sc::delivery_kind delivery, int damage)
		{
			int edited = damage;
			sc::hook_creature_on_attack hook{.context = context,
			                                 .victim = sc::victim_kind::player,
			                                 .victim_id = victim_id,
			                                 .delivery = delivery,
			                                 .base_damage = damage,
			                                 .damage = edited};
			static_cast<void>(table.fire(hook));
			return edited;
		};
		const auto awarded = [&](sc::hook_table& table)
		{
			std::uint64_t edited = base_experience;
			sc::hook_creature_on_death hook{
				.context = context, .killer_id = attacker_id, .base_experience = base_experience, .experience = edited};
			static_cast<void>(table.fire(hook));
			return edited;
		};

		fake.set_between(rolled_absorb);
		sc::hook_table berserk = table_of(sc::entity_modifier_id::berserk);
		spawn_it(berserk);
		check(strikes(berserk, sc::delivery_kind::melee, melee_damage) == 2 * melee_damage &&
		          strikes(berserk, sc::delivery_kind::arrow, melee_damage) == melee_damage &&
		          strikes(berserk, sc::delivery_kind::spell, melee_damage) == melee_damage &&
		          awarded(berserk) == base_experience && fake.subtitles().empty(),
		      "entity modifiers: berserk doubles its melee blows only, adds no experience, and sets no subtitle");

		sc::hook_table warded = table_of(sc::entity_modifier_id::warded);
		spawn_it(warded);
		const bool rolled_in_range = fake.last_low() == sc::absorbing_settings::default_absorb_min_percent &&
		                             fake.last_high() == sc::absorbing_settings::default_absorb_max_percent;
		check(rolled_in_range && struck(warded, sc::delivery_kind::spell, big_damage) == big_damage - rolled_absorb &&
		          struck(warded, sc::delivery_kind::field, big_damage) == big_damage - rolled_absorb &&
		          struck(warded, sc::delivery_kind::melee, big_damage) == big_damage &&
		          struck(warded, sc::delivery_kind::arrow, big_damage) == big_damage &&
		          struck(warded, sc::delivery_kind::spell, tiny_damage) == tiny_damage &&
		          awarded(warded) == base_experience + base_experience * rolled_absorb / percent_hundred,
		      "entity modifiers: warded rolls 21 to 80, cuts spell and field damage by it (never to 0), spares swings "
		      "and arrows, and the experience grows by the share");

		sc::hook_table armored = table_of(sc::entity_modifier_id::armored);
		spawn_it(armored);
		check(struck(armored, sc::delivery_kind::melee, big_damage) == big_damage - rolled_absorb &&
		          struck(armored, sc::delivery_kind::arrow, big_damage) == big_damage - rolled_absorb &&
		          struck(armored, sc::delivery_kind::spell, big_damage) == big_damage &&
		          struck(armored, sc::delivery_kind::field, big_damage) == big_damage &&
		          awarded(armored) == base_experience + base_experience * rolled_absorb / percent_hundred,
		      "entity modifiers: armored cuts swing and arrow damage by its share and spares spells and fields");

		// The share survives a reboot: a saved state loads into a fresh instance, which does not re-roll.
		const sc::script* armored_instance = armored.instance_of(*registry.find(sc::entity_modifier_id::armored));
		const nlohmann::json saved = armored_instance != nullptr ? armored_instance->save_state() : nlohmann::json();
		fake.set_between(rolled_absorb + 1);
		sc::hook_table restored(cost);
		const bool restored_built =
			restored.add_instance(*registry.find(sc::entity_modifier_id::armored), sc::instance_key{.durable_id = self_ucid}, &saved);
		spawn_it(restored);
		check(restored_built && struck(restored, sc::delivery_kind::melee, big_damage) == big_damage - rolled_absorb,
		      "entity modifiers: an absorbing share is saved and comes back as it was, never re-rolled");

		sc::hook_table poisonous = table_of(sc::entity_modifier_id::poisonous);
		const std::size_t calls_before = fake.statuses().size();
		const auto touched = [&](sc::delivery_kind delivery, bool killed)
		{
			sc::hook_creature_after_hit hook{.context = context,
			                                 .attacker_id = attacker_id,
			                                 .delivery = delivery,
			                                 .damage = melee_damage,
			                                 .hp_left = big_damage,
			                                 .killed = killed};
			static_cast<void>(poisonous.fire(hook));
			return fake.statuses().size();
		};
		const std::size_t after_arrow = touched(sc::delivery_kind::arrow, false);
		const std::size_t after_kill = touched(sc::delivery_kind::melee, true);
		const std::size_t after_touch = touched(sc::delivery_kind::melee, false);
		const modifier_test_world::status_call poisoned_attacker =
			after_touch > calls_before ? fake.statuses().back() : modifier_test_world::status_call{};
		check(after_arrow == calls_before && after_kill == calls_before && after_touch == calls_before + 1 &&
		          poisoned_attacker.target_id == attacker_id && poisoned_attacker.name == "poison" &&
		          poisoned_attacker.magnitude == poisonous_magnitude && poisoned_attacker.duration_ms == poison_duration &&
		          poisoned_attacker.source_id == self_ucid && fake.last_percent() == percent_hundred &&
		          awarded(poisonous) == base_experience + base_experience * 15 / percent_hundred,
		      "entity modifiers: poisonous poisons whoever strikes it in melee (not an arrow, not the killing blow), "
		      "credited to it, and the experience grows by 15%");

		// The aura: berserk and poisonous each name one by default, set as the creature appears and again as a saved one is placed.
		const std::size_t auras_before = fake.auras().size();
		spawn_it(berserk);
		const std::size_t after_berserk = fake.auras().size();
		spawn_it(poisonous);
		const std::size_t after_spawn = fake.auras().size();
		sc::hook_creature_after_spawn restored_spawn{.context = context, .cause = sc::spawn_cause::restored_after_reboot};
		static_cast<void>(poisonous.fire(restored_spawn));
		const bool berserk_aura = after_berserk == auras_before + 1 && fake.auras().at(auras_before).target_id == self_ucid &&
		                          fake.auras().at(auras_before).name == sc::berserk_settings::default_aura;
		const bool poisonous_aura = fake.auras().size() == after_spawn + 1 && fake.auras().back().target_id == self_ucid &&
		                            fake.auras().back().name == sc::poisonous_settings::default_aura;
		check(berserk_aura && after_spawn == auras_before + 2 && poisonous_aura,
		      "entity modifiers: berserk puts berserk_aura on its creature at spawn; poisonous puts poisonous_aura on its "
		      "creature at spawn and again when a saved one is placed");

		sc::hook_table venomous = table_of(sc::entity_modifier_id::venomous);
		const std::size_t venom_before = fake.statuses().size();
		const auto bitten = [&](sc::delivery_kind delivery, int damage)
		{
			sc::hook_creature_after_attack hook{.context = context,
			                                    .victim = sc::victim_kind::player,
			                                    .victim_id = victim_id,
			                                    .delivery = delivery,
			                                    .damage = damage,
			                                    .killed = false};
			static_cast<void>(venomous.fire(hook));
			return fake.statuses().size();
		};
		const std::size_t after_spell = bitten(sc::delivery_kind::spell, melee_damage);
		const std::size_t after_nothing = bitten(sc::delivery_kind::melee, 0);
		const std::size_t after_bite = bitten(sc::delivery_kind::melee, melee_damage);
		const modifier_test_world::status_call poisoned_victim =
			after_bite > venom_before ? fake.statuses().back() : modifier_test_world::status_call{};
		check(after_spell == venom_before && after_nothing == venom_before && after_bite == venom_before + 1 &&
		          poisoned_victim.target_id == victim_id && poisoned_victim.name == "poison" &&
		          poisoned_victim.magnitude == venomous_magnitude && poisoned_victim.source_id == self_ucid &&
		          awarded(venomous) == base_experience + base_experience * 20 / percent_hundred,
		      "entity modifiers: venomous poisons the victim of its melee blow that did damage, and the experience "
		      "grows by 20%");

		sc::hook_table explosive = table_of(sc::entity_modifier_id::explosive);
		std::int32_t death_spell = 0;
		sc::spell_hits death_hits = sc::spell_hits::enemies_only;
		sc::hook_creature_before_death dying{
			.context = context, .killer_id = attacker_id, .death_spell_id = death_spell, .death_spell_hits = death_hits};
		static_cast<void>(explosive.fire(dying));
		const auto cast_cost = [&](std::int32_t spell_id, int base_cost)
		{
			int cost_paid = base_cost;
			sc::hook_creature_on_cast hook{.context = context, .spell_id = spell_id, .base_mana_cost = base_cost, .mana_cost = cost_paid};
			static_cast<void>(explosive.fire(hook));
			return cost_paid;
		};
		constexpr int blast_cost = 40;
		const int other_cost = cast_cost(other_spell, blast_cost);
		const int blast_paid = cast_cost(death_spell, blast_cost);
		const int second_blast = cast_cost(death_spell, blast_cost);
		check(death_spell == sc::explosive_settings::fire_strike.id && death_hits == sc::spell_hits::everyone &&
		          other_cost == blast_cost && blast_paid == 0 && second_blast == blast_cost &&
		          awarded(explosive) == base_experience + base_experience * 20 / percent_hundred,
		      "entity modifiers: explosive names Fire Strike as its death spell for everyone, the blast costs no "
		      "mana (once), and the experience grows by 20%");

		// --- the spawn split, on the real catalog ---
		sc::script_registry live;
		sc::register_entity_modifiers(live);
		sim.m_scripts.self_test_replace_registry(std::move(live));
		sim.m_scripts.self_test_seed(seed);
		sim.m_scripts.set_modifier_chance_percent(modifier_chance);
		const npc rolled = self_test_creature(self_ucid + 1, field->identity.id, field->centre.x, field->centre.y);
		std::unordered_map<std::uint16_t, int> picks;
		for (int spawn = 0; spawn < seeded_spawns; ++spawn)
		{
			++picks[static_cast<std::uint16_t>(sim.m_scripts.pick_modifier(rolled, *orc, false))];
		}
		const auto share = [&picks](sc::entity_modifier_id id)
		{ return static_cast<double>(picks[static_cast<std::uint16_t>(id)]) / seeded_spawns; };
		const auto within = [](double measured, double wanted) { return std::abs(measured - wanted) <= share_tolerance; };
		bool even = within(share(sc::entity_modifier_id{}), whole / 2.0);
		std::string shares;
		for (const auto& [id, label] : expected)
		{
			even = even && within(share(id), modifier_share);
			shares += std::format(" {} {:.4f}", label, share(id));
		}
		log::info("entity modifiers: {} seeded orc spawns at {}% - plain {:.4f},{}", seeded_spawns, modifier_chance,
		          share(sc::entity_modifier_id{}), shares);
		check(even, "entity modifiers: half the spawns are plain and the other half splits evenly across the six");

		// --- who never takes one ---
		const std::array<int, 5> named_exempt = {rabbit_id, cat_id, guard_aresden_id, guard_elvine_id, guard_neutral_id};
		bool exempt_hold = true;
		for (const int creature_id : named_exempt)
		{
			const creature_template* kind = rig.creatures.template_of(creature_id);
			const npc plain = self_test_creature(self_ucid + 2, field->identity.id, field->centre.x, field->centre.y);
			int modified = 0;
			for (int spawn = 0; spawn < exempt_picks && kind != nullptr; ++spawn)
			{
				modified += sim.m_scripts.pick_modifier(plain, *kind, false) != sc::entity_modifier_id{} ? 1 : 0;
			}
			exempt_hold = exempt_hold && kind != nullptr && modified == 0;
		}
		std::size_t eligible_types = 0;
		bool filter_holds = true;
		for (const auto& [creature_id, kind] : rig.creatures.templates())
		{
			const bool takes = !sim.m_scripts.registry().modifiers_for(creature_id).empty();
			eligible_types += takes ? 1 : 0;
			const bool keeper = kind.invulnerable || kind.interactable;
			filter_holds = filter_holds && !(keeper && takes) && takes == sc::modifier_may_target(kind);
		}
		check(exempt_hold && filter_holds && eligible_types >= min_eligible_types,
		      std::format("entity modifiers: the rabbit, the cat, the three guards and every keeper never take one "
		                  "({} creature types may)",
		                  eligible_types));

		// --- the status call and the death blast on the real world ---
		sim.m_scripts.set_modifier_chance_percent(0);
		creature_spawn_def spawn;
		spawn.id = 0;
		spawn.creature_id = orc_id;
		spawn.map_id = field->identity.id;
		npc fresh = sim.roll_creature(spawn, *orc, field->centre.x, field->centre.y, spawn_kind::respawn);
		const std::uint32_t fresh_ucid = fresh.entity.id();
		sim.add_npc(std::move(fresh), now, spawn_kind::respawn);
		npc* target = sim.find_npc(fresh_ucid);
		const status_effect_definition* poison = rig.spells.status_of_name("poison");
		const bool landed = target != nullptr && poison != nullptr &&
		                    sim.m_script_bridge.set_status_effect(fresh_ucid, "poison", poisonous_magnitude, poison_duration, 0);
		const bool carries = landed && std::ranges::any_of(target->statuses, [poison](const active_status& live)
		                                                   { return live.status_effect_id == poison->id; });
		const bool unknown_refused = !sim.m_script_bridge.set_status_effect(fresh_ucid, "no_such_status", 1, poison_duration, 0);
		const bool gone_refused = !sim.m_script_bridge.set_status_effect(creature_ucid_base + 40'699, "poison", 1, poison_duration, 0);
		if (target != nullptr)
		{
			target->dead = true;
		}
		const bool corpse_refused = !sim.m_script_bridge.set_status_effect(fresh_ucid, "poison", 1, poison_duration, 0);
		check(carries && unknown_refused && gone_refused && corpse_refused,
		      "entity modifiers: script_world::set_status_effect puts a status on a live creature, and refuses an unknown "
		      "status, a missing target and a corpse");

		npc blaster = sim.roll_creature(spawn, *orc, field->centre.x + 1, field->centre.y, spawn_kind::respawn);
		blaster.modifier = sc::entity_modifier_id::explosive;
		blaster.max_mp = 0;
		blaster.current_mp = 0;
		const std::uint32_t blaster_id = blaster.entity.id();
		sim.add_npc(std::move(blaster), now, spawn_kind::respawn);
		npc* bomb = sim.find_npc(blaster_id);
		const std::size_t casts_before = sim.m_pending_casts.size();
		if (bomb != nullptr)
		{
			sim.cast_death_spell(*bomb, 0, now);
		}
		const bool blasted = bomb != nullptr && sim.m_pending_casts.size() == casts_before + 1 &&
		                     sim.m_pending_casts.back().caster_id == blaster_id &&
		                     sim.m_pending_casts.back().spell.id == sc::explosive_settings::fire_strike.id &&
		                     sim.m_pending_casts.back().aim_x == bomb->entity.tile_x() &&
		                     sim.m_pending_casts.back().aim_y == bomb->entity.tile_y() &&
		                     sim.m_pending_casts.back().target_rule == cast_target_rule::everyone &&
		                     bomb->current_mp == 0;
		check(blasted, "entity modifiers: an explosive creature with no mana casts Fire Strike on its own tile at its "
		               "death, hitting everyone");

		// --- HB-0409: the aura on the real world ---
		const status_effect_definition* aura_row = rig.spells.status_of_name(sc::poisonous_settings::default_aura);
		check(aura_row != nullptr && aura_row->is_visual_only(),
		      aura_row == nullptr
		          ? "entity modifiers: hb_world status_effects has no 'poisonous_aura' row - the world data migration "
		            "(HB-0409, SQL) has not been applied to this schema, so the aura checks below cannot pass"
		          : "entity modifiers: the 'poisonous_aura' row is visual-only (no gate, tick, break, stat, group or damage change)");
		if (aura_row != nullptr)
		{
			constexpr int aura_offset = 2;
			const auto place_with = [&](sc::entity_modifier_id modifier, int x)
			{
				npc row = sim.roll_creature(spawn, *orc, x, field->centre.y, spawn_kind::respawn);
				row.modifier = modifier;
				const std::uint32_t ucid = row.entity.id();
				sim.add_npc(std::move(row), now, spawn_kind::respawn);
				return ucid;
			};
			const std::uint32_t venom_ucid = place_with(sc::entity_modifier_id::poisonous, field->centre.x + aura_offset);
			const std::uint32_t plain_ucid = place_with(sc::entity_modifier_id{}, field->centre.x - aura_offset);
			const auto aura_of = [&](std::uint32_t ucid) -> const active_status*
			{
				const npc* found = sim.find_npc(ucid);
				if (found == nullptr)
				{
					return nullptr;
				}
				const auto live = std::ranges::find_if(found->statuses, [aura_row](const active_status& status)
				                                       { return status.status_effect_id == aura_row->id; });
				return live != found->statuses.end() ? &*live : nullptr;
			};
			const active_status* carried = aura_of(venom_ucid);
			check(carried != nullptr && carried->expires_at <= status_indefinite_expiry &&
			          carried->tick_interval == 0.0 && aura_of(plain_ucid) == nullptr,
			      "entity modifiers: a Poisonous creature carries poisonous_aura with no expiry; a plain one does not");

			const bool set_again = sim.m_script_bridge.set_aura(venom_ucid, sc::poisonous_settings::default_aura);
			const bool unknown_aura_refused = !sim.m_script_bridge.set_aura(venom_ucid, "no_such_aura");
			const bool working_status_refused = !sim.m_script_bridge.set_aura(venom_ucid, "poison");
			check(set_again && unknown_aura_refused && working_status_refused && aura_of(venom_ucid) != nullptr,
			      "entity modifiers: set_aura accepts a carried aura again and refuses an unknown status and one that "
			      "does something (poison)");

			const bool cleared = sim.m_script_bridge.clear_aura(venom_ucid, sc::poisonous_settings::default_aura);
			const bool cleared_twice = sim.m_script_bridge.clear_aura(venom_ucid, sc::poisonous_settings::default_aura);
			check(cleared && !cleared_twice && aura_of(venom_ucid) == nullptr,
			      "entity modifiers: clear_aura takes the aura off a creature, and says so only the once");

			const bool effect_landed = sim.m_script_bridge.set_status_effect(plain_ucid, "poison", poisonous_magnitude, 0, 0);
			const bool effect_cleared = sim.m_script_bridge.clear_status_effect(plain_ucid, "poison");
			const npc* plain_row = sim.find_npc(plain_ucid);
			check(effect_landed && effect_cleared && plain_row != nullptr && plain_row->statuses.empty(),
			      "entity modifiers: set_status_effect with duration 0 lasts until clear_status_effect takes it off");
		}

		// --- HB-0407: a beat that kills an explosive creature pushes its death blast while the beat is applied ---
		namespace game = hb::shared::game;
		constexpr std::uint32_t killer_ucid = creature_ucid_base + 40'710;
		constexpr int blast_radius = 1;
		constexpr int lethal_blast = 100'000;
		constexpr int blast_step_ms = 200; // the ring one tile out lands this much after the cast
		constexpr double blast_step_seconds =
			static_cast<double>(blast_step_ms) / hb::shared::units::milliseconds_per_second;
		constexpr double just_after = 0.001;
		const spell_definition* damage_spell = nullptr;
		for (const auto& [id, spell_row] : rig.spells.definitions())
		{
			const bool damages = std::ranges::any_of(spell_row.outcomes, [](const spell_outcome_def& row)
			                                         { return row.kind == static_cast<int>(game::outcome_kind::damage); });
			if (damages && (damage_spell == nullptr || id < damage_spell->id))
			{
				damage_spell = &spell_row;
			}
		}
		const game::map_data* blast_ground = maps.map_of(field->identity.id);
		const bool ground_ready = damage_spell != nullptr && blast_ground != nullptr &&
		                          maps.damage_allowed(field->identity.id) &&
		                          !hb::shared::game::is_no_damage_tile(*blast_ground, field->centre.x + blast_radius, field->centre.y);
		check(ground_ready, "entity modifiers: hb_world holds a damage spell and the test ground allows damage");
		if (!ground_ready)
		{
			return check.ok();
		}
		spell_definition lethal_spell = *damage_spell;
		spell_outcome_def lethal = *std::ranges::find_if(
			lethal_spell.outcomes, [](const spell_outcome_def& row)
			{ return row.kind == static_cast<int>(game::outcome_kind::damage); });
		lethal.target = static_cast<int>(game::outcome_target::area_around_caster);
		lethal.radius = blast_radius;
		lethal.magnitude_min = lethal_blast;
		lethal.magnitude_max = lethal_blast;
		lethal.magnitude_bonus = 0;
		lethal.scale_stat = 0;
		lethal.chance_pct = outcome_chance_certain_pct;
		lethal.roll_group = 0;
		lethal.strike_count = strike_count_single;
		lethal.scatter_radius = scatter_radius_none;
		lethal.splash_damage_pct = splash_damage_pct_full;
		lethal_spell.outcomes = {lethal};
		lethal_spell.retarget_each_tick = true; // beats at their ring's time, not resolved at the cast
		lethal_spell.beat_step_ms = blast_step_ms;
		lethal_spell.mana_cost = 0;
		lethal_spell.max_hits_per_target_per_tick = 0;
		lethal_spell.max_hits_per_target_total = 0;

		// A fresh orc is rolled and forced explosive; its ucid is the answer.
		const auto place_bomb = [&](int x)
		{
			npc bomb_row = sim.roll_creature(spawn, *orc, x, field->centre.y, spawn_kind::respawn);
			bomb_row.modifier = sc::entity_modifier_id::explosive;
			bomb_row.max_mp = 0;
			bomb_row.current_mp = 0;
			const std::uint32_t ucid = bomb_row.entity.id();
			sim.add_npc(std::move(bomb_row), now, spawn_kind::respawn);
			return ucid;
		};
		npc killer_row = self_test_creature(killer_ucid, field->identity.id, field->centre.x, field->centre.y);
		killer_row.entity.set_faction(game::faction::enemy);
		sim.add_npc(std::move(killer_row), now);
		const std::uint32_t bomb_ucid = place_bomb(field->centre.x + blast_radius);
		const std::uint32_t second_bomb_ucid = place_bomb(field->centre.x - blast_radius);

		// A cast pushed while another is queued leaves the queued one where it is (a vector moved it).
		sim.m_pending_casts.clear();
		npc* killer = sim.find_npc(killer_ucid);
		const bool scheduled = killer != nullptr && sim.resolve_creature_cast(*killer, lethal_spell, killer->entity.tile_x(),
		                                                                       killer->entity.tile_y(),
		                                                                       cast_target_rule::everyone, now);
		sim.m_pending_casts.shrink_to_fit();
		const pending_cast* queued = sim.m_pending_casts.empty() ? nullptr : &sim.m_pending_casts.front();
		npc* second_bomb = sim.find_npc(second_bomb_ucid);
		if (second_bomb != nullptr)
		{
			sim.cast_death_spell(*second_bomb, 0, now);
		}
		check(scheduled && queued != nullptr && sim.m_pending_casts.size() == 2 && &sim.m_pending_casts.front() == queued,
		      "entity modifiers: a death blast pushed while another cast is queued leaves the queued cast in place");

		// The same push inside a beat: the killing cast goes on to retire whole, and the blast it started is queued.
		sim.m_pending_casts.clear();
		const bool rescheduled = killer != nullptr && sim.resolve_creature_cast(*killer, lethal_spell,
		                                                                         killer->entity.tile_x(),
		                                                                         killer->entity.tile_y(),
		                                                                         cast_target_rule::everyone, now);
		sim.m_pending_casts.shrink_to_fit();
		sim.advance_pending_casts(now + blast_step_seconds + just_after);
		const npc* dead_bomb = sim.find_npc(bomb_ucid);
		const bool blast_queued = std::ranges::any_of(sim.m_pending_casts, [bomb_ucid](const pending_cast& queued_cast)
		                                              { return queued_cast.caster_id == bomb_ucid; });
		const bool killer_retired = std::ranges::none_of(sim.m_pending_casts, [](const pending_cast& queued_cast)
		                                                 { return queued_cast.caster_id == killer_ucid; });
		check(rescheduled && dead_bomb != nullptr && dead_bomb->dead && blast_queued && killer_retired,
		      "entity modifiers: a beat that kills an explosive creature queues its blast and the killing cast still "
		      "retires whole");
		return check.ok();
	}

} // namespace hb::server

#endif
