#include "app.h"

#include "combat_config.h"
#include "combat_resolve.h"
#include "drop_tables.h"
#include "holiday_schedule.h"
#include "leveling.h"
#include "pending_entries.h"
#include "persistence.h"
#include "schema_identity.h"
#include "server_services.h"
#include "world_config.h"
#include "world_runtime.h"

#include "scripts/script_settings.h"

#include "scripts/all_scripts.h"

#include "schema/schema.h"
#include "shared/db/connection.h"
#include "shared/db/database.h"
#include "shared/db/schemas.h"
#include "shared/game/loc_reference.h"
#include "shared/game/rich_text_parse.h"
#include "shared/game/spawn.h"
#include "shared/net/cache_service.h"
#include "shared/net/ports.h"
#include "shared/net/tcp_socket.h"
#include "shared/util/claude_testing.h"
#include "shared/util/config.h"
#include "shared/util/database_config.h"
#include "shared/util/log.h"
#include "shared/util/self_test.h"
#include "shared/util/version.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace hb::server
{

	// run()'s helpers: free functions no other file calls, so app.h declares run() alone.
	namespace
	{

		// --list-script-targets: the register lists linked against the loaded catalogs, one line each; false when a
		// link fault was found.
		bool print_script_targets(const creature_service& creatures, const item_service& items, const map_service& maps)
		{
			scripts::script_registry registry;
			scripts::register_all(registry);
			const std::vector<map_identity> loaded_maps = maps.loaded_maps();
			registry.link_maps(loaded_maps);
			registry.link_items(items);
			registry.link_creatures(creatures);
			for (const std::string& line : registry.target_report(creatures, items, loaded_maps))
			{
				log::info("script targets: {}", line);
			}
			return registry.link_faults().empty();
		}

#ifdef DEF_CLAUDE_TESTING
		// An auto-increment catalog key starts at 1, so 0 is never a gameobjects row.
		constexpr std::int64_t unknown_gameobject_id = 0;

		// In-process self-test of spawn validation and reservation (no networking or seeded characters); the
		// preload's read runs against a scripted store here, and against MySQL in the handoff integration test.
		bool run_self_test(map_service& maps, const spell_service& spells, hb::shared::db::database& world,
		                   hb::shared::db::connection& database_connection)
		{
			// The fixtures below boot whole services dozens of times; their load summaries are log-file detail here,
			// so the terminal shows warnings, errors and the one summary line.
			log::set_console_level(log::level::warning);
			hb::shared::util::self_test_checks check;

			using namespace hb::shared::game;

			const std::int64_t starting_map_id = maps.id_of(starting_map_name).value_or(no_map_id);
			const auto valid = maps.resolve_spawn(starting_map_id, position_use_initial_point,
			                                      position_use_initial_point, default_spawn_direction);
			check(valid.has_value(), "initial-point spawn resolves");
			const map_data* map = maps.map_of(starting_map_id);
			check(map != nullptr, "starting map loaded");
			if (valid.has_value() && map != nullptr)
			{
				check(map->is_walkable(valid->x, valid->y), "resolved spawn is walkable");
			}

			check(!maps.resolve_spawn(no_map_id, position_use_initial_point, position_use_initial_point,
			                          default_spawn_direction).has_value(),
			      "unknown map rejected");
			check(!maps.resolve_spawn(starting_map_id, 100000, 100000, default_spawn_direction).has_value(),
			      "out-of-bounds spawn rejected");

			// Object catalog (HB-0321): the catalog loaded, an unknown id resolves to nothing, and every placed
			// object on every active map carries the display id its catalog row names.
			check(maps.gameobject_count() > 0, "gameobject catalog loaded");
			check(maps.gameobject_of(unknown_gameobject_id) == nullptr, "unknown gameobject id has no definition");
			bool placements_resolve = true;
			for (const map_identity& loaded : maps.loaded_maps())
			{
				const map_data* loaded_data = maps.map_of(loaded.id);
				if (loaded_data == nullptr)
				{
					continue;
				}
				std::vector<map_object_instance> placed;
				maps.objects_in_interest(loaded.id, 0, 0, std::max(loaded_data->width, loaded_data->height), placed);
				for (const map_object_instance& object : placed)
				{
					const gameobject_definition* definition = maps.gameobject_of(object.gameobject_id);
					placements_resolve = placements_resolve && definition != nullptr &&
					                     definition->display_id == object.display_id;
				}
			}
			check(placements_resolve, "placed objects resolve their display id through the catalog");

			// Per-category object streaming (HB-0340): a placement carries its category radius (widened to its use
			// range), and it streams at exactly that radius and not one tile past it.
			bool radii_match = true;
			bool boundary_holds = true;
			std::set<gameobject_category> categories_probed;
			for (const map_identity& loaded : maps.loaded_maps())
			{
				const map_data* loaded_data = maps.map_of(loaded.id);
				if (loaded_data == nullptr)
				{
					continue;
				}
				std::vector<map_object_instance> placed;
				maps.objects_in_interest(loaded.id, 0, 0, std::max(loaded_data->width, loaded_data->height), placed);
				for (const map_object_instance& object : placed)
				{
					const gameobject_definition* definition = maps.gameobject_of(object.gameobject_id);
					if (definition == nullptr)
					{
						continue;
					}
					const int use_range = definition->use_rule.has_value() ? definition->use_rule->use_range : 0;
					radii_match = radii_match && object.stream_radius_tiles >= use_range &&
					              object.stream_radius_tiles ==
					                  gameobject_stream_radius_tiles(definition->category, use_range);
					if (!categories_probed.insert(definition->category).second)
					{
						continue;
					}
					std::vector<map_object_instance> at_edge;
					maps.objects_streamed_to(loaded.id, object.x + object.stream_radius_tiles, object.y, at_edge);
					std::vector<map_object_instance> past_edge;
					maps.objects_streamed_to(loaded.id, object.x + object.stream_radius_tiles + 1, object.y,
					                         past_edge);
					const auto holds = [&object](const std::vector<map_object_instance>& streamed)
					{
						return std::any_of(streamed.begin(), streamed.end(), [&object](const map_object_instance& other)
						                   { return other.object_id == object.object_id; });
					};
					boundary_holds = boundary_holds && holds(at_edge) && !holds(past_edge);
				}
			}
			check(radii_match, "placed objects carry their category stream radius, widened to their use range");
			check(boundary_holds, "an object streams at exactly its radius and not one tile past it");
			check(gameobject_stream_radius_tiles(gameobject_category::prop, gameobject_use_range_max) ==
			          gameobject_use_range_max &&
			      gameobject_stream_radius_tiles(gameobject_category::building, gameobject_use_range_max) ==
			          gameobject_category_stream_radius_tiles(gameobject_category::building),
			      "a use range widens a stream radius only when it outreaches the category's");

			if (map != nullptr)
			{
				bool tested_blocked = false;
				for (int y = 0; y < map->height && !tested_blocked; ++y)
				{
					for (int x = 0; x < map->width && !tested_blocked; ++x)
					{
						if (map->is_blocked(x, y))
						{
							check(!maps.resolve_spawn(starting_map_id, x, y, default_spawn_direction).has_value(),
							      "blocked tile spawn rejected");
							tested_blocked = true;
						}
					}
				}
				check(tested_blocked, "found a blocked tile to test");
			}

			// Reservation table.
			pending_entries pending;
			pending_entry first;
			first.ticket = "aaaa";
			first.account_id = 1;
			first.deadline_seconds = 100.0;
			pending_entry second;
			second.ticket = "bbbb";
			second.account_id = 2;
			second.deadline_seconds = 100.0;
			pending.reserve(first);
			pending.reserve(second);
			check(pending.size() == 2 && pending.has_account(1), "two reservations held");

			pending_entry replacement;
			replacement.ticket = "cccc";
			replacement.account_id = 1;
			replacement.deadline_seconds = 100.0;
			pending.reserve(replacement);
			check(pending.size() == 2 && pending.find("aaaa") == nullptr && pending.find("cccc") != nullptr,
			      "re-reserve supersedes same account");

			check(pending.claim("cccc").has_value() && pending.find("cccc") == nullptr && pending.size() == 1,
			      "claim is single-use");
			pending.cancel("bbbb");
			check(pending.size() == 0, "cancel frees a reservation");

			pending_entry expiring;
			expiring.ticket = "dddd";
			expiring.deadline_seconds = 50.0;
			pending.reserve(expiring);
			check(pending.sweep(49.0) == 0 && pending.size() == 1, "sweep keeps unexpired reservations");
			check(pending.sweep(50.0) == 1 && pending.size() == 0, "sweep drops expired reservations");

			// Each check below is pure (no world/map/session needed) and pins a rule whose failure is invisible
			// or misleading in an ordinary play session - see the check's own message for what it verifies.
			check(self_test_combat_config(world_key_table().defaults()["combat"]),
			      "combat config: the default block round-trips");
			check(self_test_combat_resolve(), "combat resolve: hit, block, critical, location, percent and flat (HB-0770)");
			// HB-0262: the key table, the layered load and the reload, on files in the test's own folder.
			check(hb::shared::config::self_test_key_table(std::filesystem::current_path()),
			      "config table: types, ranges, unknown keys, comments, layering, the refusal and the change watch");
			check(self_test_world_config(std::filesystem::current_path()),
			      "world config: the key table against the parsers, the reload plan and a reload on real files");
			check(world_runtime::self_test_creature_regen(world, maps),
			      "creature regen: the wait, the tick, the restart, the switch and no sleep while wounded");
			check(world_runtime::self_test_config_apply(world, maps),
			      "config apply: a reloaded config is one swap and each new key takes effect");
			check(world_runtime::self_test_config_push(world, maps),
			      "config push: a swap updates what live sessions hold, then pushes; entry enforces stats and sends the rules");
			check(world_runtime::self_test_bag_slots(world, maps),
			      "bag slots: the limit counts slots on every way into the bag, and a pickup takes what fits");
			check(world_runtime::self_test_durability_update(world, maps),
			      "durability update: the wire and its bound, one coalesced message per tick, none when quiet");
			// HB-0326: the first click-to-use object (the mailbox) - its wire, its gate and its window's life.
			check(world_runtime::self_test_object_interaction_wire(),
			      "object wire: ids, the appended catalog id, the dialog messages and the interactions blob");
			check(world_runtime::self_test_object_use_refusal(),
			      "object use gate: each check, \"none\" for faction and item, the cooldown and the order");
			check(world_runtime::self_test_object_dialog(world, maps),
			      "object dialog: streams its type, opens in range, refuses past it, closes on request and walk-away");
			// HB-0321: placed objects block their footprint tiles, and the client is served the same footprints.
			check(map_service::self_test_tile_flags(),
			      "tile flags: object plane off the attribute byte, no-damage per tile and per map, the map_tile_flags blob");
			check(map_service::self_test_object_footprints(),
			      "object footprints: apply, overlap, removal, the cache blob and the boot refusal");
			check(drop_table_catalog::self_test_roll(),
			      "drop tables: the 1.0 entry, the 1.0 pool, rarest first, all failing, qty bounds, unknown id and NULL");
			check(drop_list_catalog::self_test_roll(),
			      "drop lists: rarest-first order, value tie break, first success stops, all-fail empty, the 1.0 pool");
			check(map_service::self_test_catalog_reload(),
			      "catalog reload: re-applied footprints, re-resolved art, and the placement refusals");
			check(map_service::self_test_shared_layouts(),
			      "map layouts: shared tiles, separate ids and teleports, and the dangling and chained refusals");
			check(maps.self_test_layouts_applied(),
			      "map layouts: each loaded map with a layout holds its layout map's tiles");
			check(maps.self_test_footprints_applied(world),
			      "object footprints: the loaded world blocks each placement's footprint and serves resource 7 to match");
			// HB-0399: entity motion rides one bundle per send, in the order it happened.
			check(world_runtime::self_test_motion_bundle_wire(),
			      "motion bundle wire: layout, round trip and every strict refusal");
			check(world_runtime::self_test_motion_batch_rules(),
			      "motion batch: the 128 cap in one send, ordinary messages close it first, move answers overtake");
			check(world_runtime::self_test_motion_ordering(world, maps),
			      "motion order: appear, step, swing, vanish in order; a player's step waits for no tick");
			check(world_runtime::self_test_step_occupancy(), "spell beat occupancy rule");
			check(world_runtime::self_test_move_rate_budget(), "anti-speedhack movement budget");
			check(world_runtime::self_test_stance_change_at_will(), "stance switches at will, a flood ends at the last request");
			check(world_runtime::self_test_roll_group_pick(), "spell outcome roll_group weighted pick");
			check(world_runtime::self_test_multi_strike_footprint(), "spell multi-strike footprint and clip");
			check(world_runtime::self_test_line_splash_footprint(), "spell corridor per-step splash footprint");
			check(world_runtime::self_test_splash_damage_share(), "spell direct-versus-splash damage share");
			check(world_runtime::self_test_speed_composition(), "status speed factor composition");
			// spells.md 4.56.
			check(world_runtime::self_test_aim_tolerance(), "spell aim one-tile target tolerance");
			check(world_runtime::self_test_regen_share_model(), "passive regen share model: Spirit refill time, variety, carry");
			check(world_runtime::self_test_regen_combat_pause(world, maps),
			      "regen: fixed wait, HP countdown frozen by combat and resumed, MP and SP unpaused, small-pool carry");
			// plans/completed/ground_fields.md; the straddle cap and u16 countdown cases repeat a fault spells.md 4.41
			// already shipped once.
			check(world_runtime::self_test_ground_field_rules(), "persistent ground field rules");
			// Poison's damage was invisible until 2026-09-07: broadcast_spell_hit was reachable only from the spell
			// resolver, so a poisoned player's HP fell without a number (see decisions/world-self-test.md).
			check(world_runtime::self_test_status_tick_readout(), "periodic status tick damage readout");
			// spells.md 4.74.
			check(world_runtime::self_test_outcome_magnitude_scaling(), "outcome magnitude scaling: the roll and the tooltip agree");
			check(world_runtime::self_test_status_chain_of_command(), "status chain of command, from field to caster to tick");
			check(world_runtime::self_test_status_tick_sweep_rules(), "status sweep: no movement gate, and the silent floor");
			// spells.md 4.77.
			check(world_runtime::self_test_status_application_aggression(), "status aggression: a harmful status is an attack");
			// spells.md 4.78.
			check(world_runtime::self_test_status_effects_wire(), "status wire: a ticking status carries its magnitude and cadence");
			// spells.md 4.79.
			check(world_runtime::self_test_death_sheds_statuses(), "death sheds every status not flagged to persist through death");
			// spells.md 4.78; found by the SQL agent writing migration 0115 (a sliver of a cast grazed a Burn to 0).
			// (see decisions/world-self-test.md)
			check(world_runtime::self_test_status_magnitude_floor(), "status magnitude floor: a sliver never lands a status at 0");
			// spells.md 4.81.
			check(world_runtime::self_test_status_reapply_strongest(), "strongest reapply: a re-cast keeps the strongest and the longest");
			// spells.md 4.50 items 15, 16, 19.
			check(world_runtime::self_test_status_gate_composition(), "status action gate composition");
			// legacy world 0096, the column separating Hold Person from Paralyze.
			check(world_runtime::self_test_damage_break_rule(), "status breaks-on-damage rule");
			// legacy world 0104. Pins the column-to-cause wiring, not when a cause is raised (a call-site fact nothing
			// guards); breaks_on_cast moved to wind-up 2026-09-08 (decisions/world-self-test.md).
			check(world_runtime::self_test_action_break_rules(), "status breaks-on-cast / breaks-on-attack rules");
			check(world_runtime::self_test_indefinite_status_lifetime(), "indefinite status lifetime and reapply");
			// A summon used to be conjured on the caster's own tile when cast at their own feet.
			// (see decisions/world-self-test.md)
			check(world_runtime::self_test_summon_placement_search(), "summon free-tile placement search");
			// resolve_landing_tile serves every placement path; pinned against the measured incident (user,
			// 2026-09-15): 1000 fresh characters landed on ~26 tiles of one row (decisions/server-tuning.md).
			check(world_runtime::self_test_landing_tile_search(), "player landing-tile occupancy fallback search");
			// service_clients' pre-entry branch had no deadline (found 2026-09-15): a connection that never sent
			// world_enter_request sat in m_clients forever (see decisions/world-self-test.md).
			check(world_runtime::self_test_pre_entry_timeout(), "pre-entry connection watchdog boundary");
			// HB-0151: wyverns killed a level-1 arrival 219 ms after Start, before its client had drawn a frame.
			check(world_runtime::self_test_arrival_grace(), "arrival grace: the window, what ends it, and what never has it");

			// Tested the SPELL's category, not whether the OUTCOME can hurt the caster, so Cancellation's self-cast
			// was skipped under safe mode (user report). (see decisions/world-self-test.md)
			check(world_runtime::self_test_self_harm_rule(), "safe attack mode's self-harm rule");
			// spells.md 4.50 item 22; pinned for TRANSPORT (length, spaces, lowercase ASCII) since a broken
			// jumble could fail the receiving client's own validation.
			check(world_runtime::self_test_chat_jumble(), "confuse language chat scrambler");
			check(world_runtime::self_test_damage_output_composition(spells),
			      "status damage output factor composition");
			// spells.md 4.73b acceptance identity: the model re-keyed a ward and moved a swing's type, and this
			// pins that no player-visible damage number moved.
			check(world_runtime::self_test_damage_type_model(spells), "damage type model acceptance identity");
			// spells.castable_in_no_damage_zone (legacy world 0081): the zone is a tile with a no_damage row in
			// hb_world map_tile_flags (HB-0757); this pins the gate itself, whatever rows exist.
			check(world_runtime::self_test_no_damage_zone_gate(), "spell no-damage-zone gate and its exemption");
			// The poison-cloud bug (spells.md; a ward blocked the damage but let the rider land anyway).
			check(world_runtime::self_test_status_immunity_gate(), "status rider immunity gate and ward composition");
			// spells.md 4.50 item 8; the only state change here that raises the dead off a town spawn.
			check(world_runtime::self_test_resurrect_eligibility(), "resurrection eligibility rule");
			// A resurrected player ran while observers saw a walk: entity::advance() never ticked, so
			// player::can_start refused action changes after death (user, 2026-09-09; decisions/world-self-test.md).
			check(world_runtime::self_test_death_action_lock(), "death action lock and its animation-clock release");
			// The gate refused the right casts but named the wrong stat: Resurrection (INT 100/SPI 200) told an
			// INT-200 character their intelligence was insufficient (found 2026-09-09; decisions/world-self-test.md).
			check(world_runtime::self_test_stat_gate_notice(), "spell cast stat gate notices and their order");
			// HB-0388: worn mana save, the damage bonus, the hand rule and the item gate - pure, then on the world.
			check(world_runtime::self_test_cast_gear(), "cast gear: mana save, damage bonus, hand rule and item gate");
			check(world_runtime::self_test_gear_casts(world, maps),
			      "gear casts: the item gate at arm, release and resolve, the save paid, the hand rule, the bonus on a "
			      "hit and a potion through its slot");
			check(world_runtime::self_test_item_slot_codes(world, maps),
			      "item slots: two rings and the third's replacement, the full-body suit both ways, cure poison");
			check(world_runtime::self_test_teleport_casts(world, maps),
			      "teleport casts: an exact landing, and the refusals (own tile, occupied, impassable, out of range, "
			      "taken during the wind-up) holding the arm and sparing the mana");
			// HB-0261: magic failure is unbuilt, so the release roll must never fizzle, whatever the INT.
			check(world_runtime::self_test_spell_success_chance(), "spell release roll never fizzles at any INT");
			// HB-0375: bow shots - the falloff curve, its clamp, the attack-circle reach, the rounding rule, the delay and
			// the wire, then real shots on the world: the arrow spent at the click, the damage landing with the arrow.
			check(world_runtime::self_test_ranged_falloff_and_reach(),
			      "ranged: falloff 100/99/82/50% at 0/1/7.5/15 tiles, the clamp, the reach circle, the delay and the wire");
			check(world_runtime::self_test_item_faction_ammo_sets(world, maps),
			      "item rules: faction locks on equip/pickup/buy, ammo by sub-type (lowest row), hero set bonus");
			check(world_runtime::self_test_ranged_shot(world, maps),
			      "ranged shot: one arrow spent from the first stack, the damage at the delay, a long critical, no "
			      "ammo, the Ctrl gate, peace as a melee swing, and an arrow wasted on the dead");
			// HB-0378: the attack_modes bits, may_strike, every Ctrl gate cell for a swing, and safe mode sparing
			// its caster from their own area spell.
			check(world_runtime::self_test_attack_modes(world, maps),
			      "attack modes: the two bits, may_strike, every gate cell for a swing, and safe mode sparing the "
			      "caster");
			// HB-0375/HB-0376: a purchase is at most one stack, a non-stacking item one at a time, and a stacking item
			// keeps one stack per id - buys, buy-backs and pickups take only the stack's room.
			check(world_runtime::self_test_shop_purchase_quantity(world, maps),
			      "shop quantity: one stack per purchase and per item id, for buys, buy-backs and pickups");
			check(world_runtime::self_test_currency_prices(world, maps),
			      "currency prices: the cost wire, gold-only gold, shortfalls, mixed buys and buy-only vendors");
			check(world_runtime::self_test_faction_shops(world, maps),
			      "faction shops: own faction and GM mode only, and GM mode buys a faction ware");
			check(world_runtime::self_test_sale_rules(world, maps),
			      "sale rules: buy_rate scaling, unsellable but repairable, no-cost listings dropped");
			check(world_runtime::self_test_city_tax_carry(world, maps),
			      "city tax carry: fractions accrue to the treasury and survive a reload");
			check(world_runtime::self_test_city_tax(world, maps),
			      "city tax: rounding, the sale, buy and buy-back credits, repair on the after-tax value, no town");
			// plans/completed/magic-shop.md sect. 8: the wire carries one verdict, so a multi-gate refusal's
			// order is the message.
			check(world_runtime::self_test_spell_learn_gate(), "magic shop learn gate refusals and their order");
			check(world_runtime::self_test_spell_shop_wire(), "magic shop messages: sizes, round trips and the row cap");
			// A pet that follows approximately right is the worst failure: an off-by-one heel or a wrongly-trimmed
			// path reads as disinterest, not a bug (user, 2026-09-08; decisions/world-self-test.md).
			check(world_runtime::self_test_summon_follow_rule(), "summon follow distance, path trim and leash");
			check(world_runtime::self_test_summon_target_inheritance(),
			      "summon target inheritance rules and the defence dial");
			// spells.md 4.67: invisibility is a combat escape, so a creature must let go of a target it can no
			// longer see - the bug it replaced survived two reports as "the AI is a bit dumb".
			check(world_runtime::self_test_chase_drop_reasons(), "npc chase drop reasons and their precedence");
			// spells.md 4.50 item 4; the `none` outcome kind was relaxed to unblock one spell and must stay
			// conditional, not re-tightened away.
			check(spell_service::self_test_outcome_validator(), "spell outcome boot validator table");
			// legacy world 0112; spells.md 4.73b, driven with synthetic forests.
			check(spell_service::self_test_aspect_closure(), "damage type model closure, rules and bounds");
			// `spells.element` still reads pre-4.73 codes on purpose - a naive tidy-up deriving display from the
			// column would put Magic Missile back under Lightning.
			check(spell_service::self_test_seeded_aspect_sets(spells), "seeded damage types and spell element sets");
			// The two Illusion wire flags were declared, written and seeded but never copied off the record, so
			// all four Illusion spells landed inert with a clean boot log (nothing observable told the states apart).
			check(hb::shared::net::cache_service::self_test_status_effect_projection(),
			      "status cache row projection and blob round trip");
			// The catch-all localization slice (HB-0666): exactly the unclaimed namespaces, no key in two slices.
			check(hb::shared::net::cache_service::self_test_loc_other(),
			      "loc_other serves exactly the namespaces no other localization slice claims");
			// HB-0840: the shared parser's per-argument ink (the client colours an item name inside a template)
			check(hb::shared::game::rich_text::self_test_argument_inks(), "rich text per-argument inks");
			// The one cache projection that is a derivation, not a copy - which outcome a description quotes, and
			// (spells.md 4.74) which set a ground-field spell's outcome lives on.
			check(hb::shared::net::cache_service::self_test_spell_tooltip_projection(),
			      "spell tooltip projection, the field payload hop and the blob round trip");
			check(item_service::self_test_unresolved_effects(), "item effect references: 0, known, unknown and negative ids");
			// HB-0388: the wands share a name per family, so text binds to every item carrying it; effects live in
			// four slots, and a use reads the first on_item_use row.
			check(item_service::self_test_shared_name_text(), "item text binds to every item sharing its name");
			check(item_service::self_test_effect_slots(), "item effect slots: the trigger picks the slot");
			check(item_service::self_test_gold_item(), "gold item: found by data, never by a fixed id");
			check(item_service::self_test_item_sets(), "item sets: a full set grants its bonus, shared pieces count twice");
			check(item_service::self_test_unique_groups(), "unique groups: a copy's groups from type, slots and affix");
			check(hb::shared::game::loc_reference::self_test(), "loc reference: the system letter's localized text");
			// HB-0840: the rarest-first roll (1.0 pool last, mid ties by value multiplier), values and load faults.
			check(self_test_affix_roll(), "item affixes: the rarest-first store roll and its 1.0 pool");
			check(self_test_affix_columns(), "item affixes: the affix_id column a copy is stored by");
			check(item_service::self_test_affix_faults(), "item affixes: the load's kind, trigger, class and band faults");
			check(world_runtime::self_test_character_presence(), "character presence query: wire, id block and verdict");
			check(world_runtime::self_test_interserver_hello(), "inter-server hb_schema hello: wire, ids and both verdicts");
			check(world_runtime::self_test_build_gate(), "build gate: admission matrix, token wire and result numbers");
			check(world_runtime::self_test_cache_update_batch(), "cache_update_batch: wire layout and round trip");
			check(world_runtime::self_test_cache_sync_split(), "cache_sync_response: split under the payload cap");
			check(world_runtime::self_test_cache_ledger_wire(), "cache ledger: wire layout, round trip and refusals");
			check(hb::shared::net::cache_service::self_test_ledger_and_pushes(),
			      "cache ledger: service ledger, hashes, fallback and per-locale push lists");
			check(world_runtime::self_test_chat_commands(), "chat commands: wire, parser, blob, resolve, link and audit");
			check(hb::shared::config::self_test_database_config(), "database config: channel and credential rules");
			check(hb::shared::schema::self_test_failed_begin(database_connection),
			      "database transaction guard: statements refused after a failed begin");
			check(hb::shared::schema::self_test_facade(database_connection),
			      "database facade: writes, reads and multi-row writes by name");
			check(world_runtime::self_test_ground_item_windows(), "ground item whole-second windows and load clamp");
			// db_off_tick P2: the write-behind worker's ordering, batching, replay, refusal and drain rules.
			check(persistence_worker::self_test_queue(), "persistence worker queue, batching and failure policy");
			// HB-0259: the checkpoint is the clock plus one multi-row write of the maps that changed.
			check(sky_service::self_test_checkpoint(), "sky checkpoint: changed maps only, atomic, and a lost map");
			check(world_runtime::self_test_player_write_units(),
			      "write-behind player units: ids, atomic money units, replay, barrier, dirty snapshots");
			// db_off_tick P4: the preload reads the whole character on the writer, in order, for the claim.
			check(world_runtime::self_test_creature_activity(), "creature activity: wake, stay awake, settle, grace, sleep");
			check(world_runtime::self_test_creature_swing_rest(), "creature swing rest: delay less variance, floored, scaled");
			// HB-0265: the sight floor, and a runtime's own decisions - acquiring mid-wander, no walk home.
			check(world_runtime::self_test_creature_sight_floor(),
			      "creature sight floor: aggressive creatures only, at spawn and on reload");
			check(world_runtime::self_test_creature_targeting(world, maps),
			      "creature targeting: acquire mid-wander, the contact-point leash, the leash pull, evade, the walk back");
			// HB-0272: the slow kiter, measured, and a summon's leash to its owner.
			check(world_runtime::self_test_leash_pull(world, maps),
			      "leash pull: a retreating target is not followed in hops; summons unchanged");
			// HB-0273: the leash measures the creature's own travel - what a ranged striker and a walled-off
			// target get.
			check(world_runtime::self_test_leash_reach(world, maps),
			      "leash reach: struck from range, outside and inside the spawn leash");
			// HB-0278: no progress for the give-up window ends a chase as a leash pull.
			check(world_runtime::self_test_chase_give_up(world, maps),
			      "chase give-up: a stuck creature gives up, is pulled and ignores that target; in reach, rooted or a pet it does not");
			// HB-0268: a boot spawns every saved creature again, on a fresh tile of its spawner's area.
			check(world_runtime::self_test_boot_placement(world, maps),
			      "boot placement: a saved creature is rolled onto a fresh tile of its spawn area, its row left to the save cycle");
			// HB-0267: the nearest candidate that passes every filter.
			check(world_runtime::self_test_acquisition_filters(world, maps),
			      "acquisition: a refused nearer candidate does not hide a valid farther one");
			// HB-0274: a posted creature beside its held post.
			check(world_runtime::self_test_posted_creature(world, maps),
			      "posted creature: beside a held post counts as back, with a retry on a timer");
			// HB-0266: fewer searches and cheaper ones, with the same answers.
			check(world_runtime::self_test_chase_replan_rule(), "chase replan: only on a change, a run-out or a block");
			check(world_runtime::self_test_path_search_identity(maps),
			      "path search identity: reused scratch equals the plain search; regions equal reachability");
			// HB-0266: the Debug instrument - read its `creature ai bench` line.
			// middleland is a hunting field (32 spawns, 377 creatures); icebound has ground a chase cannot reach.
			check(world_runtime::self_test_creature_ai_bench(world, maps, "middleland"),
			      "creature ai bench: a hunting field's population hunting seeded players");
			check(world_runtime::self_test_creature_ai_bench(world, maps, "icebound"),
			      "creature ai bench: a map with unreachable ground");
			check(world_runtime::self_test_creature_save_cycle(),
			      "creature save cycle: one gate, map order, skip, the writer's cap and shutdown");
			// HB-0253: the server reloads a changed catalog before any client is sent the new blob.
			check(world_runtime::self_test_content_refresh(),
			      "content reload: a live creature and a held item take the new definition, pools clamped");
			check(world_runtime::self_test_content_reload(world, maps),
			      "content reload: swap before push, a refused reload keeps both sides, an unchanged check is idle");
			check(world_runtime::self_test_test_spawns(world, maps),
			      "test spawns: the DEV file's bad entries skipped, its wander override, never stored, re-read by a reload");
			check(world_runtime::self_test_shop_sell_refusals(world, maps),
			      "shop sell: every refusal sends its notice (or closes a stale shop) and nothing is sold");
			check(world_runtime::self_test_spawn_tile_pick(world, maps),
			      "spawn tile pick: a walled rectangle still yields its one usable tile, a full one yields none");
			check(world_runtime::self_test_random_spawns(world, maps),
			      "random spawns: weights, town singles, followers, the cap, the distance rule, the gates, never stored");
			check(world_runtime::self_test_random_tether(world, maps),
			      "random tether: chase inside chase_distance, drop past it and wander on, -1 never drops, fixed unchanged");
			check(world_runtime::self_test_creature_cadence(world, maps),
			      "creature cadence: jitter, tick rounding, one action per beat, troll and wyvern beats, walk_ms");
			check(world_runtime::self_test_map_respawn(world, maps),
			      "map respawn: a player's map respawns, an empty one does not, the boot window, the fresh-spawn window");
			check(world_runtime::self_test_preload_duplicate(world, maps),
			      "preload: one character per account, named in the refusal; a forced logout marks and holds (HB-0900)");
			check(world_runtime::self_test_entry_recall(world, maps),
			      "entry recall: a bad saved position is recalled home, a total failure refused (HB-0483)");
			check(world_runtime::self_test_entry_recall_round_trip(world, maps),
			      "entry recall round trip: the recall rewrites the row, the next login is not recalled (HB-0483)");
			check(world_runtime::self_test_post_action_move_hold(world, maps), "post-action move hold (HB-0354)");
			check(world_runtime::self_test_async_preload(),
			      "async preload: ordered read, ownership, nothing partial, the claim carries the character");
			// HB-0395 groundwork (server-B): the fire points and creature mana.
			check(world_runtime::self_test_item_fire_points(world, maps),
			      "item fire points: every arrival, departure, unequip and gold gain passes its point with its cause");
			check(world_runtime::self_test_spawn_kinds(world, maps),
			      "spawn kinds: every spawn path rolls and spawns with its own kind");
			check(world_runtime::self_test_map_creature_limit(world, maps),
			      "map creature limit: the count follows every kind; at the limit a fixed respawn, a random group and a "
			      "summon are refused, below it they proceed; no row takes the default 1000");
			check(world_runtime::self_test_creature_mana_regen(world, maps),
			      "creature mana: own interval, 1-5% a regen, capped, nothing asleep, nothing caught up");
			check(world_runtime::self_test_gm_mode(world, maps),
			      "gm mode: wire, enter notice, /gm, observer broadcast, world chat to all, audit detail");
			check(world_runtime::self_test_spawn_command(world, maps),
			      "spawn command: by id and name, plain and modified, never persisted, each refusal named");
			check(world_runtime::self_test_item_commands(world, maps),
			      "item commands: chat_value wire, /createitem limit and force, /removeitem over-ask, query gate, audit");
			check(world_runtime::self_test_kill_command(world, maps),
			      "kill command: a bare /kill refused, --radius kills credit the GM, players and invulnerable spared, bad radius refused");
			check(world_runtime::self_test_bag_overflow(world, maps),
			      "bag overflow: newest rows past the ceiling mailed in letters of five, uiids kept, a refusal returns them");
			check(world_runtime::self_test_affix_paths(world, maps),
			      "affix paths: Agile, Poisonous, copy prices, drop / pickup and sell / buy-back rolls, the wire");
			check(world_runtime::self_test_dyes(world, maps),
			      "dyes: use_item_on_item wire, bag and worn dye persisted and broadcast, refusals free, Clear, relog");
			check(world_runtime::self_test_combat_stats(world, maps),
			      "combat stats: profile from gear, blocked, behind, dodged, the creature block hook, the coalesced send");
			check(world_runtime::self_test_cast_on_attack(world, maps),
			      "cast on attack: INT met -> bolt only, short -> melee only; refusals, hand rule, boot checks, Magic and exp");
			check(world_runtime::self_test_invulnerable_target(world, maps),
			      "invulnerable target: forced swing, bolt, single and area spell, status and prey all refused");
			check(world_runtime::self_test_god_mode(world, maps),
			      "god mode: every damage path lands 0, no death, no prey/retaliation/summons/strike, chase dropped, off restores");
			check(world_runtime::self_test_special_items_wire(),
			      "special items wire: 0x0248 10 bytes, 28-byte effect row, glow, worn_glow, creature categories");
			check(world_runtime::self_test_special_items(world, maps),
			      "special items: ability states, one-ability rule, half-health, chill, break, untouchable, Blood, bonuses, reach");
			check(world_runtime::self_test_unique_groups_paths(world, maps),
			      "unique groups: equip limit, GM obeys, pickup, GM grant, entry shed, letter home, refused take and unit");
			check(world_runtime::self_test_mana_recovery(world, maps),
			      "mana recovery: profile sums, the converting funnel and its live cap, recovery percent per pool");
			check(world_runtime::self_test_stat_absorb(world, maps),
			      "stat absorb: element absorb per kind under the cap, stacking, broken pieces; pendant stats past 200");
			check(world_runtime::self_test_damage_dice(),
			      "damage dice: hammer 3d7, giant sword 2d11+3, demon slayer 4d7+2, bell-shaped rolls, STR 72 x1.144");
			check(world_runtime::self_test_creature_drops(world, maps),
			      "creature drops: the 1999 spiral, blocked and full tiles skipped, gold range, no-drop cases, 9-pass layout");
			check(world_runtime::self_test_impact_line(world, maps),
			      "impact line: band width and sides, the 2x2 zone, beats, the hit cap with free splash, the caster's safe aim");
			check(world_runtime::self_test_ray(world, maps),
			      "ray: band steps direct and sides splash, once per tile, stops before the zone; zone one beat; caps 1/1");
			check(world_runtime::self_test_revive_jail(world, maps),
			      "revive: citizens to the Hall of Rebirth, enemy-city death to the jail, traveler to the start; jail lock");
			check(world_runtime::self_test_debug_teleport_table(world, maps),
			      "debug teleports: query/table wire, refusals, the reply carries the map's rows and every loaded map");
			check(world_runtime::self_test_gm_character_commands(world, maps),
			      "gm character commands: spell_forgotten wire, bot grant and blob, target guard, level, stats, spells");
			check(world_runtime::self_test_holidays(world, maps),
			      "holidays: holiday_changed to entered sessions only and only on a change; /holiday tag, none, --auto, both and unknown");
			check(world_runtime::self_test_player_statistics(world, maps),
			      "player statistics: taps, session close, replayed close, crash close, the kept cap, play time, the sweep");
			check(holiday_schedule::self_test(),
			      "holidays: json parse (good, wrap-around, bad entries), window edges, force, world_enter + holiday_changed wire");
			check(world_runtime::self_test_path_choice_wire(),
			      "path wire: request/result round trips, ids 0x021F/0x0220, world_enter tail, archetypes blob");
			check(world_runtime::self_test_paths(world, maps),
			      "paths: creation set worn + flagged, refusals, free low-INT spells, bag only, already_chosen, revert");
			check(world_runtime::self_test_swing_resolution_wire(),
			      "swing resolutions: wire round trip, 15-byte entries, id 0x021E, refusals");
			check(world_runtime::self_test_pending_swings(world, maps),
			      "pending swings: impact timing, cancel by flinch and death, DoT no flinch, impact re-checks, creatures");
			check(world_runtime::self_test_requirement_rules(),
			      "item requirements: melee minimum, hard requirements, full stats with gear, wind-up timing, wire");
			check(world_runtime::self_test_item_requirements(world, maps),
			      "item requirements: equip refusals, half-STR swing, auto-unequip to bag and feet, AGI bow bonus");
			check(world_runtime::self_test_whispers(world, maps),
			      "whispers: wire, delivery and echo, to_self, unknown name, text gates, presence, chat log queue");
			check(world_runtime::self_test_chat_links(world, maps),
			      "chat links: token, wire, forged link stripped, delivery record, scope, rate, frozen, offline, gone");
			check(world_runtime::self_test_social(world, maps),
			      "social: wire, add refusals, caps, remove, visibility per field, presence push, ignore filtering");
			check(world_runtime::self_test_mail(world, maps),
			      "mail: wire, gate, send refusals, atomic send and its revert, open, take, delete-return, expiry, GM and "
			      "system mail, the 30 and the 100, load and arrivals, buckets");
			check(world_runtime::self_test_warehouse_wire(),
			      "warehouse wire: ids, notices, layouts and refusals, the stage table's rules, the move causes");
			check(world_runtime::self_test_warehouse(world, maps),
			      "warehouse: entry keeps storage out of the bag, storage read, open, store, merge, full, revert, expand, "
			      "take, bag full, the Shared tab across two characters, ledger, leave");
			check(world_runtime::self_test_warehouse_overflow(world, maps),
			      "warehouse overflow: the newest rows past capacity mailed at an open, the letter split, the ledger, a "
			      "refused letter put back");
			check(world_runtime::self_test_provenance(world, maps),
			      "item provenance: id kept through drop/pickup and sale/buy-back, mint provenance, the hand-off "
			      "compare-and-swap, dupe quarantine and flags, one-copy repair, deleted holder, destruction, entry check");
			check(world_runtime::self_test_refusals(world, maps),
			      "refusals: refused grants, gold, a removal, level gold and a craft leave memory equal to the database");
			check(world_runtime::self_test_item_uiid(world, maps),
			      "item uiid: the stack rule's guard, the sequences apart and their end, the boot sweep, S6 folding a type "
			      "into the ledger, the wire's uiid fields");
			check(world_runtime::self_test_ledger(world, maps),
			      "stack ledger: drop and pickup postings, grace and enforce corrections, the overdraft refusal, a refused "
			      "unit taken back, the world-entry opening");
			check(world_runtime::self_test_ledger_audit(world, maps),
			      "stack ledger audit: the fold and reads, drift and its adjustment, a read overlapping a refusal, the "
			      "orphan sweep, the id seeding, the cadence");
			check(world_runtime::self_test_ledger_boot(world, maps),
			      "stack ledger boot: a type joining opens every offline holder, a type made whole records and splits its "
			      "rows within each holder's room, overflow goes to system letters");
			check(world_runtime::self_test_citizenship(world, maps),
			      "citizenship: traveler cap banking, hall town, a notice per refusal, the grant");
			check(world_runtime::self_test_recall_scroll(world, maps),
			      "recall scroll: a cast_on_self scroll recalls its reader and a refused one is kept");
			check(world_runtime::self_test_engagement_switch(world, maps),
			      "engagement switch: both directions, a traveler, the wrong town, the cooldown and the criminal");
			check(world_runtime::self_test_map_and_world_points(world, maps),
			      "map points: login, warp, logout and shutdown once each; world_every_second once a second");
			// HB-0395 groundwork (server-A): the health, damage, attack, target, status, cost and creature-cast points.
			check(world_runtime::self_test_health_funnel_outcome(world, maps),
			      "health funnel: returns the damage applied; spell, arrow and field show it, grace showing 0");
			check(world_runtime::self_test_creature_damage_point(world, maps),
			      "creature damage: one outgoing point for a player victim and a creature victim");
			check(world_runtime::self_test_attack_gate_reach(world, maps),
			      "attack gate: one reach decision strikes either victim at reach and neither past it");
			check(world_runtime::self_test_target_switch_keeps_leash(),
			      "target switch: the leash anchor and the give-up clock stand");
			check(world_runtime::self_test_status_end_funnel(world, maps),
			      "status end: expiry, every break, death and both dispels pass the funnel; apply names its carrier");
			check(world_runtime::self_test_arm_time_spell_cost(world, maps),
			      "arm-time cost: worked out at the arm, charged from it at the resolve, forgotten on a cancel");
			check(world_runtime::self_test_creature_cast_target_rule(world, maps),
			      "creature cast: faction spares its own side, everyone does not, keepers never; paid from its mana");
			check(world_runtime::self_test_creature_cast_outlives_caster(world, maps),
			      "dying caster: the blast lands after the caster dies and after its body is gone");
			// HB-0395 wave 2 (server-B2): the script settings, strings, text and state files.
			check(scripts::self_test_script_files(std::filesystem::current_path()),
			      "script files: settings written, partial, bad at boot and live; string ids; subtitle slots; state round "
			      "trips, random spawns, a broken file and a resumed modifier");
			// HB-0395 wave 2 (server-A2): the script framework on probe scripts.
			check(world_runtime::self_test_script_hook_chain(world, maps),
			      "script chain: order across a creature's slots and a player's tables, end_chain, edits, faults, teardown");
			check(world_runtime::self_test_script_registry(world, maps),
			      "script registry: unique ids and names, cardinality faults, named ids, settings, relink");
			check(world_runtime::self_test_script_modifiers(world, maps),
			      "script modifiers: the chance then the weights, never an ineligible one, summon_use, one instance");
			check(world_runtime::self_test_script_flags(world, maps),
			      "script flags: a summon runs its type's scripts, boss_mode keeps a woken creature awake");
			check(world_runtime::self_test_summon_owner_side(world, maps),
			      "summon owner side: no script pick, owner hit or held chase makes a summon target its owner's side");
			// HB-0406: the six creature modifiers.
			check(world_runtime::self_test_entity_modifiers(world, maps),
			      "entity modifiers: berserk, warded, armored, poisonous, venomous, explosive; the even split; the exempt");
			// HB-0395 wave 3: every catalogue hook at its fire point, on probe scripts.
			check(world_runtime::self_test_script_hooks_creature_life(world, maps),
			      "script hooks: after spawn, wake and reload, on_regen for both pools, before_despawn, at their points");
			check(world_runtime::self_test_script_hooks_creature_decisions(world, maps),
			      "script hooks: engage, chase, disengage, before_attack, on_attack for a swing and a spell, cast, refusal");
			check(world_runtime::self_test_script_hooks_combat(world, maps),
			      "script hooks: on_hit per kind, attacker first, after_hit, retaliate, kill credit, death spell, end_chain");
			check(world_runtime::self_test_script_hooks_player(world, maps),
			      "script hooks: player chain order, gold, cast cost, regen, item cancels, map and world hooks");
			check(world_runtime::self_test_script_hooks_inert_and_gaps(world, maps),
			      "script hooks: an inert subscriber changes nothing; subtitle, items reload and spell checks");
			// HB-0401 / HB-0405: declared attacks, then the guards' scripts.
			check(world_runtime::self_test_declared_attacks(world, maps),
			      "declared attacks: picked by the gap, the chase stops at the farthest usable, a critical's bonus lands");
			check(world_runtime::self_test_guard_scripts(world, maps),
			      "guard scripts: linked to the three guards alone; critical within 4, a Lightning swing at 50% across 1-6");
			check(world_runtime::self_test_beast_scripts(world, maps),
			      "beast scripts: cyclops critical to 3 and Lightning to 6, hellhound critical to 2 and Lightning to 6, at 50%");
			// HB-0413: the combat modules and creature entity scripts.
			check(world_runtime::self_test_combat_modules(world, maps),
			      "combat modules: the cast-first odds, the bonus flag, the aim past the target, the wyvern's adjacent swing");
			check(world_runtime::self_test_creature_entity_scripts(world, maps),
			      "creature entity scripts: each of the 23 creatures runs its own entity script; boss_mode on the six bosses");
			check(world_runtime::self_test_unicorn(world, maps),
			      "unicorn: neutral until struck by a player or a creature, fights back, neutral again after");
			check(world_runtime::self_test_creature_cast_cooldown(world, maps),
			      "cast cooldown: can_cast asks spell, mana and cooldown; a cast out or out of range starts it");
			check(world_runtime::self_test_peace_rules(world, maps),
			      "peace rules: no player may harm the neutral guard; a traveler is never a criminal");
			check(world_runtime::self_test_summon_owner_stream(world, maps),
			      "summon owner: a summon streams its owner's current id; the two wire fields round-trip");
			check(world_runtime::self_test_pets(world, maps),
			      "pets: a worn pendant's pet follows its owner's visibility, unequip and death; never a target");
			check(world_runtime::self_test_spell_grants(world, maps),
			      "spell grants: a worn item grants its spell through equip, swap, break, drop and entry");
			check(world_runtime::self_test_professions(world, maps),
			      "professions: strike gates, depletion and respawn, gain falloff, wear per two strikes, learn and "
			      "unlearn; the mastery curve unchanged");
			check(world_runtime::self_test_rocks(world, maps),
			      "rocks: the pool filters match the render tool; the cap, cluster decay and closure, one roll per spawn, "
			      "tier weights, the 24 h tile cooldown, the boot decision and restore, and the depletion hook");
			check(world_runtime::self_test_trees(world, maps),
			      "trees: Hatchet gates, strikes per log by skill, the shared log, the fell and the return in place, "
			      "and the region rebuild cost");
			check(world_runtime::self_test_herbs(world, maps),
			      "herbs: the pools per group, the cap, the fill and spacing, berry clusters, claims, the respawn in "
			      "area, the wire, every gate and cancel, the roll, the yield, the gain and the viewers' bundle");
			check(world_runtime::self_test_alchemy_wire(),
			      "alchemy wire: ids 0x0240..0x0246, notices 76..79, the constants and kinds 23..26, the seven "
			      "messages' sizes, round trips and refusals");
			check(world_runtime::self_test_alchemy(world, maps),
			      "alchemy: the roll curve, the loader rules, the match, the book, the probe and its rate gate, the note, "
			      "the brew gates, interrupts, a batch's consumption and gain, and a discovery");
			check(world_runtime::self_test_placed_objects(world, maps),
			      "placed objects: placement refusals, the object and its lifetime on the wire, one per owner with the 5 s "
			      "tail, Despawn, and expiry on the tick");
			check(world_runtime::self_test_cooking(world, maps),
			      "cooking: station open gates and movement lock, the cook state machine (batch, cancel, hit, fire gone, "
			      "failure), the Traveler / GM learn rule, and the per-profession curve");
			check(world_runtime::self_test_fishing(world, maps),
			      "fishing: the rules, the five messages, cast refusals, the strike table and window, a catch (fish, "
			      "wear, mastery), the interrupts and the viewers' bobber bundle");
			check(world_runtime::self_test_summon_logout(world, maps),
			      "summon logout: the owner leaving lays their summons down dead; no experience, no drop, count released");
			check(world_runtime::self_test_summon_lifecycle(world, maps),
			      "summon lifecycle: appears on the conjuring tick; lasts the setting; dismissed past 2x the radius "
			      "or on another map");
			check(world_runtime::self_test_faction_enforcer(world, maps),
			      "faction enforcer: the nearest enemy of either kind, a same-faction player only once struck, neutral "
			      "guards on creatures alone");

			// The three models must stay MySQL-ready (plan P3): each message is one reason validate(mysql) refused.
			const std::vector<std::string> mysql_problems = hb::shared::schema::mysql_model_problems();
			for (const std::string& problem : mysql_problems)
			{
				log::error("mysql model problem: {}", problem);
			}
			check(mysql_problems.empty(), "database models validate for the MySQL dialect");

			// world_self_test_verify.ps1 matches "world self-test PASSED" in the log.
			log::set_console_level(log::level::info);
			hb::shared::util::report_self_test_summary("world self-test");
			return check.ok();
		}
#endif

	} // namespace

	int run(const std::vector<std::string_view>& arguments)
	{
		log::info("Helbreath World Server {}", hb::shared::version_string(hb::shared::component::server));
		log::debug("source state: {} ({})", hb::shared::commit_sha(),
		           hb::shared::source_clean() ? "clean" : "dirty working tree, build id is a fingerprint");
		// The databases are versioned apart from the servers (.claude/docs/versioning/release_versioning.md),
		// so the release the shipped migrations belong to is worth stating alongside.
		log::info("database release {}", hb::shared::release_version(hb::shared::component::sql));
		// The login server must run the same hb_schema build; the inter-server hello compares this.
		log::debug("hb_schema {}", schema_library_hash());

		// An OPERATOR flag (parsed in every build, not a test hook): honoured in DEV only, and hb_schema copies
		// each schema before applying anything (schema/schema.h, destructive_policy).
		bool allow_destructive_schema = false;
		for (std::size_t i = 1; i < arguments.size(); ++i)
		{
			if (arguments[i] == "--allow-destructive-schema")
			{
				allow_destructive_schema = true;
			}
		}

		// An OPERATOR flag, every build: re-record the checksum of an already-run migration whose file changed (it
		// never re-runs). Repeatable "--accept-changed-migration <id>", one per migration; hb_schema enforces DEV only
		// (policy_admitted) and logs the warning; one boot, then off.
		std::vector<std::string> accept_changed_migrations;
		for (std::size_t i = 1; i < arguments.size(); ++i)
		{
			if (arguments[i] != "--accept-changed-migration")
			{
				continue;
			}
			if (i + 1 >= arguments.size() || arguments[i + 1].starts_with("--"))
			{
				log::error("--accept-changed-migration needs a migration id after it");
				return 1;
			}
			accept_changed_migrations.emplace_back(arguments[++i]);
		}

		// An OPERATOR flag, every build: put columns in declared order for this boot's ensure_schema only. Never persisted.
		const bool reorder_columns =
			std::find(arguments.begin(), arguments.end(), "--reorder-columns") != arguments.end();

		// "--list-script-targets": every script's filter step over the catalogs, printed per script and per creature
		// type, then exit (plan creature_scripting 2c). An OPERATOR flag: a scripter checks a filter with no server.
		const bool list_script_targets =
			std::find(arguments.begin(), arguments.end(), "--list-script-targets") != arguments.end();

		// "--write-default-config <file>": write the commented worldserver.json (every key at its default) and exit.
		// An OPERATOR flag: it is how the tracked bin/server/worldserver.json is regenerated after a key is added.
		for (std::size_t i = 1; i + 1 < arguments.size(); ++i)
		{
			if (arguments[i] == "--write-default-config")
			{
				const bool written = hb::shared::config::write_template(
					world_key_table(), std::filesystem::path(arguments[i + 1]), world_config_header());
				return written ? 0 : 1;
			}
		}

		// "--run-seconds <n>": exit after n seconds. "--self-test": run the in-process checks and exit.
		double run_seconds = 0.0;
		bool self_test = false;
#ifdef DEF_CLAUDE_TESTING
		// "--resave-creatures": every world save writes every creature (the save's full cost, measured).
		bool resave_creatures = false;
		// "--npc-activation-radius <tiles>": measure the tick at another activation radius (0 = the shipped one).
		int npc_activation_radius = 0;
		for (std::size_t i = 1; i < arguments.size(); ++i)
		{
			const std::string_view arg = arguments[i];
			if (arg == "--self-test")
			{
				self_test = true;
			}
			else if (arg == "--run-seconds" && i + 1 < arguments.size())
			{
				run_seconds = std::stod(std::string(arguments[i + 1]));
			}
			else if (arg == "--resave-creatures")
			{
				resave_creatures = true;
			}
			else if (arg == "--npc-activation-radius" && i + 1 < arguments.size())
			{
				npc_activation_radius = std::stoi(std::string(arguments[i + 1]));
			}
		}
#else
		static_cast<void>(self_test);
#endif

		// worldserver.json, then worldserver.local.json over it (untracked, optional), checked whole against the key
		// table. A fault in either stops the boot: the server never runs on defaults it was not asked for.
		const std::filesystem::path config_file{world_config_file_name};
		const std::filesystem::path local_config_file = hb::shared::config::local_override_of(config_file);
		const std::optional<hb::shared::config::candidate> loaded_config =
			hb::shared::config::load_at_boot(world_key_table(), config_file, local_config_file, world_config_header());
		if (!loaded_config.has_value())
		{
			return hb::shared::config::config_refused_exit_code;
		}
		const nlohmann::json& config = loaded_config->document;
		const std::vector<std::string> config_rule_faults = cross_check_world_config(config);
		if (!config_rule_faults.empty())
		{
			for (const std::string& fault : config_rule_faults)
			{
				log::error("config REFUSED: {}", fault);
			}
			log::error("config REFUSED: {} fault(s) in the config files - the server will not start. Fix the file(s) "
			           "and start it again.",
			           config_rule_faults.size());
			return hb::shared::config::config_refused_exit_code;
		}
		const std::filesystem::path assets_dir = config.value("assets_dir", std::string("."));
		const std::optional<hb::shared::db::database_config> database_settings =
			hb::shared::config::load_database_config(config, world_config_file_name);
		if (!database_settings.has_value())
		{
			return 1;
		}

		// The world server ensures world, waits for the login server's player, then ensures gamedata (P4). A
		// self-test boot ensures world alone, so it never waits on a login server.
		hb::shared::schema::side_options schema_options;
		schema_options.assets_dir = assets_dir;
		schema_options.policy = allow_destructive_schema ? hb::shared::schema::destructive_policy::allow_dev_only
		                                                 : hb::shared::schema::destructive_policy::refuse;
		schema_options.world_only = self_test || list_script_targets;
		schema_options.reorder_columns = reorder_columns;
		schema_options.accept_changed_migrations = accept_changed_migrations;
		if (reorder_columns)
		{
			log::info("--reorder-columns: this boot reorders columns of hb_world and hb_gamedata to the declared order");
		}
		if (allow_destructive_schema)
		{
			log::warning("--allow-destructive-schema: this boot may apply schema changes that lose data "
			             "(DEV only; each schema is copied before any is applied)");
		}
		hb::shared::db::connection database_connection;
		if (!database_connection.open(*database_settings) ||
		    !hb::shared::schema::ensure_world_side(database_connection, schema_options))
		{
			return 1;
		}
		hb::shared::db::database& world = database_connection.view(hb::shared::db::schema_kind::world);

		// HB-0582: the DEV-only test spawns file. Named here and only on a DEV build; TEST and PROD pass none, and the
		// demo builds its own catalogs without this path, so neither ever reads one.
		// A Debug build as well (DEF_CLAUDE_TESTING): a Release build holds none of it, whatever its channel.
		test_spawns_file test_spawns;
#ifdef DEF_CLAUDE_TESTING
		if (hb::shared::channel() == hb::shared::build_channel::dev)
		{
			test_spawns = assets_dir / test_spawns_directory / test_spawns_file_name;
		}
#endif

		// Each catalog's rows hashed BEFORE it is loaded (HB-0253): the cache check reloads a catalog whose hash
		// has moved since, so an edit landing between the two is picked up by the first check, never missed. The
		// object catalog loads with the maps, so this comes first.
		content_fingerprints loaded_at{};
		for (const content_group group : all_content_groups)
		{
			loaded_at[content_group_index(group)] = content_reload::fingerprint(world, group, test_spawns);
		}

		// Load the active maps the world admits players to, and confirm the starting map's
		// initial point is a valid spawn (the enter-game path uses this same resolution).
		map_service maps;
		if (!maps.load(assets_dir / "maps", world))
		{
			return 1;
		}

		// Load the creature templates + their map spawns (the live population is built from these at boot).
		creature_service creatures;
		if (!creatures.load(world, test_spawns))
		{
			return 1;
		}
		creatures.screen_test_spawns(maps);

		// Load the base item definitions + their localized text (the static item catalog a player's owned
		// instances reference by item_id; resolved to a display_id when an inventory is sent to a client).
		item_service items;
		if (!items.load(world))
		{
			return 1;
		}

		// Load the NPC dialogue authoring tables (offerings / greetings / talk tree) - the server's
		// validation copy of what the client receives through the content cache.
		dialogue_service dialogue;
		if (!dialogue.load(world))
		{
			return 1;
		}

		// Load the shop authoring tables (capability flags + buyable listings); an NPC's Shop offering
		// resolves into these at open time (.claude/design/plans/completed/shop-dialog.md).
		shop_service shops;
		if (!shops.load(world))
		{
			return 1;
		}

		// legacy world 0055. The boot validator drops any outcome row missing a reference its kind
		// needs, so a mis-authored spell is caught here rather than at cast time.
		spell_service spells;
		if (!spells.load(world))
		{
			return 1;
		}

		// Load the spell shops (legacy world 0118; .claude/design/plans/completed/magic-shop.md sect. 6). AFTER the spell
		// catalog, because a listing naming a spell the catalog lacks is dropped here rather than offered.
		spell_shop_service spell_shops;
		if (!spell_shops.load(world, spells))
		{
			return 1;
		}
		const auto spawn = maps.resolve_spawn(maps.id_of(hb::shared::game::starting_map_name).value_or(no_map_id),
		                                      hb::shared::game::position_use_initial_point,
		                                      hb::shared::game::position_use_initial_point,
		                                      hb::shared::game::default_spawn_direction);
		if (spawn.has_value())
		{
			log::debug("starting map '{}' initial spawn ({},{}) dir {} is valid", hb::shared::game::starting_map_name,
			           spawn->x, spawn->y, spawn->direction);
		}
		else
		{
			log::warning("starting map '{}' has no valid initial spawn", hb::shared::game::starting_map_name);
		}

		if (list_script_targets)
		{
			return print_script_targets(creatures, items, maps) ? 0 : 1;
		}

		// A self-test boot attached world alone (world_only), so it stops before anything needs player or gamedata.
#ifdef DEF_CLAUDE_TESTING
		if (self_test)
		{
			return run_self_test(maps, spells, world, database_connection) ? 0 : 1;
		}
#endif
		hb::shared::db::database& player = database_connection.view(hb::shared::db::schema_kind::player);
		hb::shared::db::database& gamedata = database_connection.view(hb::shared::db::schema_kind::gamedata);
#ifdef DEF_CLAUDE_TESTING
		// HB-0635: the social join against a real player schema, on a verify run's throwaway set only (the --self-test
		// boot is world-only, and the live schemas are never written by a test).
		const hb::shared::db::schema_names& schema_set = database_settings->schemas;
		const bool verify_set = std::ranges::all_of(
			std::array{&schema_set.world, &schema_set.player, &schema_set.gamedata, &schema_set.logistics},
			[](const std::string* name) { return name->starts_with(hb::shared::db::verify_prefix); });
		if (verify_set)
		{
			if (!self_test_social_join(database_connection))
			{
				log::error("self-test failed: social list join against the player schema");
				return 1;
			}
			log::info("self-test passed: social list join against the player schema");
			if (!self_test_affix_cleanup(database_connection))
			{
				log::error("self-test failed: dead affix ids cleared from the carriers");
				return 1;
			}
			log::info("self-test passed: dead affix ids cleared from the carriers");
		}
#endif

		// The write-behind worker (db_off_tick P2): its own connection, opened on its own thread once the main
		// connection has ensured all three schemas. Declared before the runtime so it outlives it.
		persistence_settings worker_settings{};
		// The cache recheck's reader (db_off_tick sect. 7): its own connection and thread; hb_world is read-only
		// after boot, so it needs no place in the write order, and no linger.
		persistence_settings reader_settings{};
		reader_settings.name = std::string(persistence_reader_name);
		reader_settings.flush_linger = std::chrono::milliseconds::zero();
		bool recheck_on_writer = false;
#ifdef DEF_CLAUDE_TESTING
		// Measurement only: a Debug world may override the batching knobs to time the crash window, and put the
		// recheck back on the writer to measure what the reader removed.
		if (const auto tuning = config.find("claude_testing_persistence"); tuning != config.end())
		{
			worker_settings.flush_linger = std::chrono::milliseconds{
				tuning->value("flush_linger_ms", static_cast<std::int64_t>(worker_settings.flush_linger.count()))};
			worker_settings.max_ops_per_transaction =
				tuning->value("max_ops_per_transaction", worker_settings.max_ops_per_transaction);
			const std::string anchor =
				tuning->value("linger_anchor", std::string(linger_anchor_name(worker_settings.anchor)));
			const std::optional<linger_anchor> parsed_anchor = linger_anchor_from_name(anchor);
			if (!parsed_anchor.has_value())
			{
				log::error("persistence: TESTING override - unknown linger_anchor '{}' (worker_wake or oldest_unit)",
				           anchor);
				return 1;
			}
			worker_settings.anchor = *parsed_anchor;
			recheck_on_writer = tuning->value("cache_recheck_on_writer", recheck_on_writer);
			log::warning("persistence: TESTING override - linger {} ms, anchor {}, up to {} statement(s) per "
			             "transaction, cache recheck on the {}",
			             worker_settings.flush_linger.count(), linger_anchor_name(worker_settings.anchor),
			             worker_settings.max_ops_per_transaction, recheck_on_writer ? "writer" : "reader");
		}
#endif
		persistence_worker persistence(
			std::make_unique<mysql_persistence_backend>(*database_settings, persistence_writer_name), worker_settings);
		if (!persistence.start())
		{
			return 1;
		}
		persistence_worker cache_reader(
			std::make_unique<mysql_persistence_backend>(*database_settings, persistence_reader_name), reader_settings);
		if (!recheck_on_writer && !cache_reader.start())
		{
			return 1;
		}
		persistence_worker& recheck_worker = recheck_on_writer ? persistence : cache_reader;

		if (!hb::shared::net::tcp_socket::startup())
		{
			log::error("socket startup failed");
			return 1;
		}

		const auto interserver_port =
			config.value("interserver_port", hb::shared::net::world_interserver_port);
		const auto game_port = config.at("port").get<std::uint16_t>();
		const auto bind_address = config.at("bind_address").get<std::string>();

		// Every tunable the runtime reads, built from the checked document; a reload builds the same thing again.
		const world_config tuning = build_world_config(config);

		// the server-owned sky: the global day-night clock + a weather sim per loaded map, resumed
		// from hb_gamedata so restarts (and crashes, via the periodic checkpoint) keep the same sky
		sky_service sky(tuning.sky);
		// A map whose teleports lead to exactly one other map is a building, whose weather reference is that
		// map; sky_service resolves the chain transitively (building -> hall -> town).
		const std::vector<map_identity> loaded_maps = maps.loaded_maps();
		std::unordered_map<std::int64_t, std::int64_t> references;
		for (const map_identity& map : loaded_maps)
		{
			const std::vector<std::int64_t> dests = maps.dest_maps_of(map.id);
			if (dests.size() == 1)
			{
				references.emplace(map.id, dests.front());
			}
		}
		log::debug("sky: {} building map(s) inherit weather from a reference", references.size());
		sky.load(gamedata, loaded_maps, references);

		world_runtime runtime(world, maps, creatures, items, dialogue, shops, spells, spell_shops, sky,
		                      persistence, recheck_worker, tuning, interserver_port, game_port, bind_address);
		runtime.set_content_fingerprints(loaded_at);
		runtime.set_assets_dir(assets_dir); // request_content_reload reads new data migrations here (HB-0477)
		runtime.set_test_spawns_file(test_spawns); // every content reload re-reads it (HB-0582)
		// HB-0751: the authored holiday windows; the world re-checks the date every minute and tells its clients.
		runtime.load_holiday_schedule(assets_dir / holiday_schedule::directory_name / holiday_schedule::file_name);
		// HB-0815: the grass tile ids the herb spawner reads, beside holidays.json.
		runtime.load_herb_ground(assets_dir / herb_ground_directory / herb_ground_file_name);
		// HB-0794: the per-player statistics, <assets>/data/statistics/players; deploy_assets.py leaves statistics alone.
		runtime.open_player_statistics(player_statistics_store::directory_under(assets_dir));
		// The hot reload (HB-0262): the loop asks this every few seconds and swaps a changed config between ticks.
		config_reloader reloader(config_file, local_config_file, *loaded_config);
		runtime.set_config_reloader(&reloader);
		// The script files (HB-0395): settings in <assets>/scripts, state in <assets>/scripts/metadata, before run() spawns.
		runtime.open_script_files(assets_dir / scripts::script_settings_files::directory_name);
#ifdef DEF_CLAUDE_TESTING
		runtime.set_resave_every_creature(resave_creatures);
		if (npc_activation_radius > 0)
		{
			log::warning("world: TESTING override - creature activation radius {} tile(s)", npc_activation_radius);
			runtime.set_npc_activation_radius(npc_activation_radius);
		}
#endif
		const int code = runtime.run(player, gamedata, run_seconds);

		hb::shared::net::tcp_socket::shutdown();
		return code;
	}

} // namespace hb::server
