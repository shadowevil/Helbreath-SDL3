#include "world_runtime.h"

#include "shared/game/relationship.h"
#include "shared/game/spell.h"
#include "shared/util/log.h"
#include "shared/util/units.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// The world runtime's spell outcomes: each beat and every resolve_*_outcome, scan included.
// Members declared in world_runtime.h.

namespace hb::server
{

	namespace unix_time = hb::shared::util;
	namespace units = hb::shared::units;

	// --- SCAN (#67; .claude/design/plans/partial/spells.md 4.60) ---

	void world_runtime::send_scan_result(client_session& caster, std::uint32_t target_id,
	                                     const std::string& target_name, int hp, int max_hp, int mp,
	                                     int max_mp)
	{
		// A snapshot to the caster alone (spells.md 4.60) on its own message: action_notice has no payload and
		// chat text would be server-composed. The values ride and the client localizes; the name rides raw.
		hb::shared::net::spell_scan_result result;
		result.target_id = target_id;
		result.target_name = target_name;
		result.hp = hp;
		result.max_hp = max_hp;
		result.mp = mp;
		result.max_mp = max_mp;
		caster.conn.queue_message(result.serialize());
	}

	bool world_runtime::outcome_needs_player_caster(int kind)
	{
		namespace game = hb::shared::game;
		switch (static_cast<game::outcome_kind>(kind))
		{
		case game::outcome_kind::steal_ground_item:
		case game::outcome_kind::summon:
		case game::outcome_kind::resurrect:
		case game::outcome_kind::scan_vitals:
		case game::outcome_kind::teleport_to_aim:
			return true;
		default:
			return false;
		}
	}

	void world_runtime::apply_spell_beat(pending_cast& pending, const scheduled_application& application,
	                                     client_session* caster, double now)
	{
		namespace game = hb::shared::game;

		const spell_definition& spell = pending.spell;
		const spell_outcome_def& outcome = spell.outcomes[application.outcome_index];
		const std::uint32_t caster_id = pending.caster_id;

		const auto note_victim = [this, &pending](const std::string& note)
		{
			this->note_victim(pending, note);
		};

		// A theft, a summon, a resurrection or a scan acts for a player: a creature's cast skips it (HB-0395).
		if (caster == nullptr && outcome_needs_player_caster(outcome.kind))
		{
			note_victim(std::format("tile ({},{}) o{} skip {} - no player caster", application.tile_x,
			                        application.tile_y, outcome.ordinal, outcome_kind_name(outcome.kind)));
			return;
		}

		// create_item on the caster or a target entity grants to the bag (below); on a tile or area it places on
		// the ground, on an EMPTY tile too (1999 Create Food, Game.cpp:19282), so it resolves before the loop.
		const bool grants_to_bag = outcome.target == static_cast<int>(game::outcome_target::caster) ||
		                           outcome.target == static_cast<int>(game::outcome_target::target_entity);
		if (static_cast<game::outcome_kind>(outcome.kind) == game::outcome_kind::create_item && !grants_to_bag)
		{
			const std::string tile_label =
				std::format("tile ({},{}) o{} +{}ms", application.tile_x, application.tile_y, outcome.ordinal,
				            application.offset_ms);
			const item_definition* def = m_items.definition_of(outcome.item_id);
			const game::map_data* map = m_maps.map_of(pending.map_id);
			if (def == nullptr)
			{
				note_victim(std::format("{} skip create_item {} not in the item catalog", tile_label,
				                        outcome.item_id));
			}
			else if (map == nullptr || !map->is_walkable(application.tile_x, application.tile_y))
			{
				// The 1999 guard: an item is created only where a body could stand (not the aim rule of 2026-09-06).
				note_victim(std::format("{} skip create_item - tile is not walkable", tile_label));
			}
			else
			{
				// No owner, so no owner window: a conjured item is free for all, and its row belongs to nobody.
				write_unit conjured = atomic_unit(unit_ground_conjure);
				item_identity identity;
				identity.creation = spell_item_creation(pending); // HB-0885
				const std::uint32_t first_pile = m_next_ground_item_id; // HB-0845: a refused conjure leaves the ground
				const std::uint32_t placed =
					spawn_ground_item(pending.map_id, application.tile_x, application.tile_y, *def,
					                  outcome.quantity, def->max_durability, std::nullopt, conjured, 0, std::nullopt,
					                  identity);
				if (placed != 0)
				{
					ledger_mint(conjured, ground_of(placed), def->id, outcome.quantity, ledger_source::spell); // HB-0887
				}
				if (!conjured.ops.empty())
				{
					undo_piles_on_refusal(conjured, first_pile);
					m_persistence.enqueue(std::move(conjured));
				}
				note_victim(placed != 0 ? std::format("{} create_item '{}' x{} on the ground (instance {})",
				                                      tile_label, def->item_name, outcome.quantity, placed)
				                        : std::format("{} skip create_item '{}' - tile stack is full",
				                                      tile_label, def->item_name));
				if (placed != 0)
				{
					// Audited at info: an item from nothing leaves no other trace.
					log::info("spell audit: caster {} CREATED {}x '{}' on the ground at {} ({},{}) via '{}' "
					          "cast {} (instance {})",
					          caster_id, outcome.quantity, def->item_name, m_maps.label_of(pending.map_id),
					          application.tile_x,
					          application.tile_y, spell.spell_name, pending.cast_id, placed);
				}
			}
			return; // a ground placement has no per-occupant half; nothing below applies to it
		}

		// Summon (empty tile) and resurrect (a corpse the occupant walk skips) resolve above the loop and roll
		// no chance_pct (no 1999 resist on resurrect, Game.cpp:19965). The label is built lazily.
		const auto tile_label_of = [&application, &outcome]
		{
			return std::format("tile ({},{}) o{} +{}ms", application.tile_x, application.tile_y,
			                   outcome.ordinal, application.offset_ms);
		};
		// Possession (spells.md 4.50 item 29): a remote pickup, on the tile whoever stands there (user). No
		// chance roll; the caster is always the taker.
		if (static_cast<game::outcome_kind>(outcome.kind) == game::outcome_kind::steal_ground_item)
		{
			const std::string tile_label = tile_label_of();
			std::string detail;
			const bool took = take_top_ground_item(*caster, pending.map_id, application.tile_x,
			                                       application.tile_y, true, detail);
			note_victim(std::format("{} possession: {}", tile_label, detail));
			if (took)
			{
				// Audited at info: an item changed hands by spell, so the log must say whose.
				log::info("spell audit: caster {} POSSESSED the top ground item at {} ({},{}) via '{}' cast {}",
				          caster_id, m_maps.label_of(pending.map_id), application.tile_x, application.tile_y,
				          spell.spell_name,
				          pending.cast_id);
			}
			return; // a tile theft has no per-occupant half
		}
		if (static_cast<game::outcome_kind>(outcome.kind) == game::outcome_kind::summon)
		{
			const std::string tile_label = tile_label_of();
			std::string summon_note;
			// The aim is not passed (user, 2026-09-08): the creature lands on a free tile near the SUMMONER.
			const npc* placed = summon_creature(*caster, outcome, pending.map_id, now, summon_note);
			note_victim(std::format("{} summon {}", tile_label, summon_note));
			if (placed != nullptr)
			{
				// Audited at info, naming the tile the body actually entered on (not the aim, since 2026-09-08).
				log::info("spell audit: caster {} SUMMONED '{}' (creature {}) on '{}' ({},{}) via '{}' cast {} "
				          "- ucid {}, {}/{} summons alive",
				          caster_id, placed->internal_name, placed->creature_id, m_maps.label_of(pending.map_id),
				          placed->entity.tile_x(), placed->entity.tile_y(), spell.spell_name, pending.cast_id,
				          placed->entity.id(), live_summon_count(caster->character_id),
				          m_combat.spells.summon_max_per_caster);
			}
			return;
		}
		if (static_cast<game::outcome_kind>(outcome.kind) == game::outcome_kind::resurrect)
		{
			const std::string tile_label = tile_label_of();
			client_session* body = dead_player_at(pending.map_id, application.tile_x, application.tile_y);
			if (body == nullptr)
			{
				// Not a notice: the cast passed its gates, so a late refusal would read as a bug (ground_fields.md 9).
				note_victim(std::format("{} resurrect - no body on the tile", tile_label));
				return;
			}
			if (!may_resurrect(caster_id, pending.map_id, body->entity.id(), body->map_id, body->dead,
			                   body->entered))
			{
				note_victim(std::format("{} resurrect refused on player {}", tile_label, body->entity.id()));
				return;
			}
			offer_resurrection(*body, *caster, now);
			note_victim(std::format("{} resurrect OFFERED to player {} ('{}'), {:.0f}s to answer", tile_label,
			                        body->entity.id(), body->name,
			                        static_cast<double>(m_combat.spells.resurrect_offer_ms) /
			                            units::milliseconds_per_second));
			return;
		}

		// Teleport (HB-0411) moves the CASTER to the cast's aim, whatever tile this application names: no chance roll,
		// and a second application of the same cast finds the caster already there and does nothing.
		if (static_cast<game::outcome_kind>(outcome.kind) == game::outcome_kind::teleport_to_aim)
		{
			resolve_teleport_to_aim_outcome(pending, *caster, tile_label_of());
			return;
		}

		// Who is on this tile now: a moving entity is on two tiles, each with its share (spells.md 4.4b).
		std::vector<tile_occupancy> occupants;
		collect_tile_occupants(pending.map_id, application.tile_x, application.tile_y, now, occupants);

		// Is this an attack (spells.md 4.58)? A property of the cast, answered once.
		const bool offensive = spell.category == static_cast<int>(game::spell_category::offensive);

		for (const tile_occupancy& who : occupants)
		{
			client_session* victim_player = who.player;
			npc* victim_npc = who.creature;
			const std::uint32_t victim_id =
				victim_player != nullptr ? victim_player->entity.id() : victim_npc->entity.id();
			// The common prefix of every victim note; the hit-cap block below appends its budget answer to it.
			pending.found.insert(victim_id);
			std::string label =
				std::format("{} {} ({},{}) o{} +{}ms x{:.2f}{}", victim_player != nullptr ? "player" : "npc",
				            victim_id, application.tile_x, application.tile_y, outcome.ordinal,
				            application.offset_ms, who.share,
				            pending.anchored.contains(victim_id) ? "" : " WALKED-IN");
			// The graze (spells.md 4.4b) scales damage magnitude only, rounded with no floor. A restore or grant is
			// not a graze: it pays in full, once, on the entity's LOGICAL tile (the slide is render-only).
			const bool on_logical_tile =
				(victim_player != nullptr ? victim_player->entity.tile_x() : victim_npc->entity.tile_x()) ==
					application.tile_x &&
				(victim_player != nullptr ? victim_player->entity.tile_y() : victim_npc->entity.tile_y()) ==
					application.tile_y;

			// The caster in their own spell (spells.md 4.58): skipped if the spell cannot target self, or safe mode
			// is on and the outcome HARMS (outcome_harms_subject) - not by category, which broke self-Cancellation.
			const status_effect_definition* named_status =
				static_cast<game::outcome_kind>(outcome.kind) == game::outcome_kind::apply_status
					? m_spells.status_of(outcome.status_effect_id)
					: nullptr;
			// An unknown status row reads as an affliction: the safe direction for the caster.
			const bool self_harm = outcome_harms_subject(outcome.kind,
			                                             named_status == nullptr || !named_status->positive);
			if (victim_id == caster_id && (!spell.can_target_self || (self_harm && pending.safe_attack)))
			{
				note_victim(std::format("{} skip self (can_target_self {}, safe_attack {}, harms {})", label,
				                        spell.can_target_self ? 1 : 0, pending.safe_attack ? 1 : 0,
				                        self_harm ? 1 : 0));
				continue;
			}
			// HB-0883: an impact_line aimed past impact_caster_safe_aim_tiles never touches its caster, impact or splash.
			const bool impact_line =
				static_cast<game::outcome_target>(outcome.target) == game::outcome_target::impact_line;
			if (victim_id == caster_id && impact_line && pending.impact_spares_caster)
			{
				note_victim(std::format("{} skip self (impact_line aimed past {} tiles)", label,
				                        impact_caster_safe_aim_tiles));
				continue;
			}
			// God's Hand: neither the ray's band nor its zone ever strikes the caster, whatever can_target_self says.
			if (victim_id == caster_id && game::is_ray_outcome_target(outcome.target))
			{
				note_victim(std::format("{} skip self (ray)", label));
				continue;
			}

			// HB-0638: an invulnerable creature is no target for harm, whoever casts it and whatever the category.
			if (self_harm && victim_npc != nullptr && refuses_harm(*victim_npc))
			{
				note_victim(std::format("{} skip invulnerable", label));
				continue;
			}
			// A creature's cast answers to its target rule (HB-0395), a player's to the permission below.
			if (pending.kind == caster_kind::creature)
			{
				if (!creature_cast_reaches(pending, self_harm, victim_player, victim_npc, now))
				{
					note_victim(std::format("{} skip target rule {} (harms {})", label,
					                        pending.target_rule == cast_target_rule::everyone ? "everyone" : "faction",
					                        self_harm ? 1 : 0));
					continue;
				}
			}
			// Permission per victim via attack_permission_of, the attacker as snapshotted at the cast. needs_force
			// is skipped under safe mode or !can_target_friendly (4.58); forbidden always is.
			else if (offensive && victim_id != caster_id)
			{
				const game::attack_permission permission = game::attack_permission_of(
					pending.caster_identity,
					victim_player != nullptr ? game::identity_of_player(victim_player->entity)
					                         : game::identity_of_creature(victim_npc->entity),
					m_combat.pvp);
				if (!spell_may_strike(permission, pending.safe_attack, pending.force_held, spell.can_target_friendly))
				{
					// the permission value: forbidden and needs_force are two different causes
					note_victim(std::format("{} skip permission={} (safe_attack {}, ctrl {}, can_target_friendly {})",
					                        label, attack_permission_name(permission), pending.safe_attack ? 1 : 0,
					                        pending.force_held ? 1 : 0, spell.can_target_friendly ? 1 : 0));
					continue;
				}
			}
			// A player-proof creature takes no harm from a player's spell of any category (HB-0401).
			else if (self_harm && victim_npc != nullptr && victim_npc->entity.is_player_proof())
			{
				note_victim(std::format("{} skip player-proof", label));
				continue;
			}

			// Hit caps (user, 2026-09-07) count DAMAGE only, so they sit above the switch (a refusal must
			// `continue`) and are gated on the kind. Heal/restore/create spend nothing; 0 means uncapped.
			// An impact_line's splash is extra damage outside every cap (HB-0883): it never spends and is never refused.
			const bool spends_hit_budget =
				static_cast<game::outcome_kind>(outcome.kind) == game::outcome_kind::damage &&
				!(impact_line && !application.direct);
			if (spends_hit_budget)
			{
				// Counted on the pending cast (across every beat); a straddled target spends two partials (4.4b).
				int& taken = pending.hits_this_tick[victim_id];
				if (spell.max_hits_per_target_per_tick > 0 && taken >= spell.max_hits_per_target_per_tick)
				{
					note_victim(std::format("{} skip hit cap per_tick {} (taken {})", label,
					                        spell.max_hits_per_target_per_tick, taken));
					continue;
				}
				if (spell.max_hits_per_target_total > 0 && taken >= spell.max_hits_per_target_total)
				{
					note_victim(std::format("{} skip hit cap total {} (taken {})", label,
					                        spell.max_hits_per_target_total, taken));
					continue;
				}
				// The per-strike cap (user, 2026-09-07): a budget per (outcome, strike, victim), under the two
				// cast-wide caps; the tightest wins.
				int& taken_this_strike = pending.hits_this_strike[pack_strike_key(
					application.outcome_index, application.strike_index, victim_id)];
				if (spell.max_hits_per_target_per_strike > 0 &&
				    taken_this_strike >= spell.max_hits_per_target_per_strike)
				{
					note_victim(std::format("{} skip hit cap per_strike {} (strike {} taken {})", label,
					                        spell.max_hits_per_target_per_strike, application.strike_index,
					                        taken_this_strike));
					continue;
				}
				// Charged before the resist roll: a resisted hit still reached you and still costs.
				++taken;
				++taken_this_strike;
				// Stamped on every line this application writes, so a cap is readable.
				label += std::format(" hit #{}", taken);
			}
			else
			{
				// Stamped too, so "cap 3, four outcomes landed" reads as the answer, not a failed cap.
				label += " NOT-A-HIT";
			}

			// A leash-pulled creature evades harm from outside its spawn leash (HB-0272): damage says so every
			// time, a rider once per victim per cast - the immune rule.
			if (victim_npc != nullptr && self_harm && strike_evaded(*victim_npc, caster_id))
			{
				const bool first_word = pending.announced_evaded.insert(victim_id).second;
				if (spends_hit_budget || first_word)
				{
					announce_evaded(pending.cast_id, caster_id, victim_id, spell.id, spell.element, application.direct);
				}
				note_victim(std::format("{} EVADED - leash pull", label));
				continue;
			}

			// Per-target chance roll: the 1999 resist check, as data (chance_pct); a failure is a resisted hit. A
			// creature's cast has no hit roll until resistance arrives (user, 2026-10-07).
			const bool resisted = pending.kind == caster_kind::player &&
			                      outcome.chance_pct < outcome_chance_certain_pct &&
			                      m_roll.range(1, outcome_chance_certain_pct) > outcome.chance_pct;
			// Gain 3 (HB-0490): a harmful outcome reaching a player trains the resist of the spell's element.
			if (victim_player != nullptr && self_harm && victim_id != caster_id)
			{
				note_spell_resist(*victim_player, spell.element, resisted);
			}
			// Gain 2: the cast reached someone. A self-cast counts as +2 deliberately (user: affecting anything counts).
			pending.affected_target = true;

			switch (static_cast<game::outcome_kind>(outcome.kind))
			{
			case game::outcome_kind::damage:
				resolve_damage_outcome(pending, application, caster, spell, outcome, victim_player, victim_npc, victim_id,
				                       caster_id, label, resisted, who.share, now);
				break;
			case game::outcome_kind::heal:
				resolve_heal_outcome(pending, application, caster, spell, outcome, victim_player, victim_npc, victim_id,
				                     caster_id, label, resisted, who.share, now);
				break;
			case game::outcome_kind::apply_status:
				resolve_apply_status_outcome(pending, application, caster, spell, outcome, victim_player, victim_npc, victim_id,
				                             caster_id, label, resisted, who.share, now);
				break;
			case game::outcome_kind::remove_status:
				resolve_remove_status_outcome(pending, application, spell, outcome, victim_player, victim_npc, victim_id,
				                              caster_id, label, resisted, now);
				break;
			case game::outcome_kind::restore_pool:
				resolve_restore_pool_outcome(pending, application, caster, spell, outcome, victim_player, victim_npc, victim_id,
				                             caster_id, label, resisted, on_logical_tile, now);
				break;
			case game::outcome_kind::drain_pool:
				resolve_drain_pool_outcome(pending, application, spell, outcome, victim_player, victim_npc, victim_id, caster_id,
				                           label, resisted, who.share);
				break;
			case game::outcome_kind::teleport:
				resolve_teleport_outcome(pending, application, spell, victim_player, victim_id, caster_id, label, resisted,
				                         on_logical_tile);
				break;
			case game::outcome_kind::scan_vitals:
				resolve_scan_vitals_outcome(pending, application, *caster, spell, victim_player, victim_npc, victim_id, caster_id,
				                            label, resisted);
				break;
			case game::outcome_kind::damage_durability:
				resolve_damage_durability_outcome(pending, application, spell, outcome, victim_player, victim_id, caster_id,
				                                  label, resisted, on_logical_tile);
				break;
			case game::outcome_kind::create_item:
				resolve_create_item_grant_outcome(pending, application, spell, outcome, victim_player, victim_id, caster_id,
				                                  label, resisted, on_logical_tile);
				break;
			case game::outcome_kind::none:
				// Cosmetic (spells.md 4.50 item 4): draws and applies nothing, by design. Its own case so the
				// default's "no resolver" never fires on it; the beat was emitted at schedule time.
				break;
			default:
				// Only satiate_hunger (item-only) or a newer hb_world's code reach here, both refused by the boot
				// validator; the tile-level kinds return before the loop.
				log::debug("spells: '{}' outcome {} kind {} has no resolver", spell.spell_name, outcome.id,
				           outcome.kind);
				note_victim(std::format("{} skip kind {} has no resolver", label,
				                        outcome_kind_name(outcome.kind)));
				break;
			}
		}
	}

	void world_runtime::note_victim(pending_cast& pending, const std::string& note)
	{
		note_victim(pending.victim_notes, pending.victim_notes_kept, pending.victim_notes_dropped, note);
	}

	void world_runtime::note_victim(std::string& victim_notes, int& notes_kept, int& notes_dropped,
	                                const std::string& note)
	{
		if (notes_kept >= spell_debug_max_victim_notes)
		{
			++notes_dropped;
			return;
		}
		if (!victim_notes.empty())
		{
			victim_notes += "; ";
		}
		victim_notes += note;
		++notes_kept;
	}

	void world_runtime::resolve_damage_outcome(pending_cast& pending, const scheduled_application& application,
	                                           client_session* caster, const spell_definition& spell,
	                                           const spell_outcome_def& outcome, client_session* victim_player,
	                                           npc* victim_npc, std::uint32_t victim_id, std::uint32_t caster_id,
	                                           const std::string& label, bool resisted, double occupancy_share,
	                                           double now)
	{
		namespace game = hb::shared::game;

		const int rolled = resisted ? 0 : roll_outcome_magnitude(outcome, pending.caster_stats);
		// Order: caster output scale (4.50 item 18, times the worn magic damage bonus/penalty, HB-0388) -> splash_pct
		// (user, 2026-09-07) -> graze -> the victim's protection; splash scales this roll, never re-rolls. Aspects
		// are the resolve-time copy (0112). A creature's cast has no output scale: its base damage (HB-0395).
		const double status_scale = caster != nullptr
		                                ? catalog_damage_output_scale(m_spells, caster->statuses, spell.aspects)
		                                : hb::shared::game::damage_modifier_factor_normal;
		const double output_scale = fold_damage_output_factor(status_scale, pending.caster_magic_damage_factor);
		const int rolled_output = scale_damage_output(rolled, output_scale);
		const int splashed = application.direct
			                     ? rolled_output
			                     : splash_scaled_magnitude(rolled_output, outcome.splash_damage_pct);
		const int grazed = graze_paid(splashed, occupancy_share);
		// Magic mitigation (spells.md 4.39): statuses only, never armour, rounded with no floor so an authored
		// 100 is total immunity (legacy world 0078).
		const std::vector<active_status>& victim_statuses =
			victim_player != nullptr ? victim_player->statuses : victim_npc->statuses;
		// The same aspect set on the victim's side (0112): one ward row on an element covers every spell of it.
		const double magic_scale = catalog_protection_scale(m_spells, victim_statuses, spell.aspects);
		const bool immune = !resisted && magic_scale <= 0.0;
		// HB-0488: a player's worn element absorb, after the statuses (never immunity: it is capped)
		const double worn_scale = victim_player != nullptr ? worn_element_scale(*victim_player, spell.aspects) : 1.0;
		const int amount = protection_scaled_damage(grazed, magic_scale * worn_scale);
		// Experience follows the authored switch alone, splash included (HB-0881); field outcomes author it off.
		const health_source source =
			caster != nullptr && outcome.grants_experience
				? struck_by(*caster)
				: health_source{nullptr, caster_id};
		// The pool before the blow, so the record states the applied delta, not the roll.
		const int hp_before =
			victim_player != nullptr ? victim_player->current_hp : victim_npc->current_hp;
		health_outcome landed;
		if (victim_player != nullptr)
		{
			// a player victim always gets the caster's session, so a splash kill is still judged
			landed = apply_health_delta(*victim_player, -amount, health_source{caster, caster_id}, nullptr, now,
			                            damage_delivery::spell);
		}
		else
		{
			landed = apply_health_delta(*victim_npc, -amount, source, nullptr, now, damage_delivery::spell);
		}
		const bool killed = landed.killed;
		const int hp_after =
			victim_player != nullptr ? victim_player->current_hp : victim_npc->current_hp;
		// Direct or splash, with the roll before and after the cut, so "why did I take 2" reads left to right.
		const std::string splash_label =
			application.direct ? std::string(" direct")
			                   : std::format(" splash {}%", outcome.splash_damage_pct);
		const std::string splash_cut =
			application.direct ? std::string() : std::format(" -> {}", splashed);
		// The output scale, printed only when it moved something.
		const std::string output_cut =
			output_scale == hb::shared::game::damage_modifier_factor_normal
				? std::string()
				: std::format(" output x{:.2f} -> {}", output_scale, rolled_output);
		note_victim(pending, std::format("{} damage{} rolled {}{}{} grazed {} magic x{:.2f} paid {}{}{} hp "
		                        "{}->{} (applied {}){}",
		                        label, splash_label, rolled, output_cut, splash_cut, grazed, magic_scale,
		                        amount, resisted ? " resisted" : "", immune ? " IMMUNE" : "", hp_before,
		                        hp_after, hp_before - hp_after, killed ? " KILLED" : ""));
		hb::shared::net::spell_hit hit;
		hit.cast_id = pending.cast_id;
		hit.caster_id = caster_id;
		hit.target_id = victim_id;
		hit.spell_id = static_cast<std::uint16_t>(spell.id);
		hit.element = static_cast<std::uint8_t>(spell.element);
		// Three different zeroes: a failed roll is resisted, a ward to nothing is immune, the rest landed.
		hit.result = static_cast<std::uint8_t>(resisted  ? game::spell_hit_result::resisted
		                                       : immune ? game::spell_hit_result::immune
		                                                : game::spell_hit_result::landed);
		hit.killed = killed ? 1 : 0;
		// Direct or splash, for the client's smaller splash number (user, 2026-09-07); from the application,
		// never inferred from the amount.
		hit.splash = application.direct ? 0 : 1;
		hit.amount = landed.damage; // what the funnel let through: an arriving player's grace shows 0
		broadcast_spell_hit(hit);
		if (immune)
		{
			// This cast has said "immune" for this victim, so its status rider will not say it again.
			pending.announced_immune.insert(victim_id);
		}
		return;
	}

	void world_runtime::resolve_heal_outcome(pending_cast& pending, const scheduled_application& application,
	                                         client_session* caster, const spell_definition& spell,
	                                         const spell_outcome_def& outcome, client_session* victim_player,
	                                         npc* victim_npc, std::uint32_t victim_id, std::uint32_t caster_id,
	                                         const std::string& label, bool resisted, double occupancy_share, double now)
	{
		namespace game = hb::shared::game;

		if (resisted)
		{
			announce_resisted(pending.cast_id, caster_id, victim_id, spell.id, spell.element,
			                  application.direct);
			note_victim(pending, std::format("{} heal resisted", label));
			return;
		}
		const int amount = graze_paid(roll_outcome_magnitude(outcome, pending.caster_stats), occupancy_share);
		// Announce what was actually restored, not the roll (a full target drew "+34", user 2026-09-06). Still
		// sent at 0: the client draws no number for it.
		const int hp_before =
			victim_player != nullptr ? victim_player->current_hp : victim_npc->current_hp;
		if (victim_player != nullptr)
		{
			apply_health_delta(*victim_player, amount, health_source{caster, caster_id}, nullptr, now,
			                   damage_delivery::spell);
		}
		else
		{
			apply_health_delta(*victim_npc, amount, health_source{caster, caster_id}, nullptr, now,
			                   damage_delivery::spell);
		}
		const int hp_after =
			victim_player != nullptr ? victim_player->current_hp : victim_npc->current_hp;
		const int restored = hp_after - hp_before;
		note_victim(pending, std::format("{} heal {} (applied {}) hp {}->{}", label, amount, restored, hp_before,
		                        hp_after));
		hb::shared::net::spell_hit hit;
		hit.cast_id = pending.cast_id;
		hit.caster_id = caster_id;
		hit.target_id = victim_id;
		hit.spell_id = static_cast<std::uint16_t>(spell.id);
		hit.element = static_cast<std::uint8_t>(spell.element);
		hit.result = static_cast<std::uint8_t>(game::spell_hit_result::landed);
		hit.killed = 0;
		// splash stays 0: the falloff is scoped to the damage kind, so a heal is never a splash hit.
		hit.amount = -restored; // healing rides as a NEGATIVE amount (4.32)
		broadcast_spell_hit(hit);
		return;
	}

	void world_runtime::resolve_apply_status_outcome(pending_cast& pending, const scheduled_application& application,
	                                                 client_session* caster, const spell_definition& spell,
	                                                 const spell_outcome_def& outcome, client_session* victim_player,
	                                                 npc* victim_npc, std::uint32_t victim_id, std::uint32_t caster_id,
	                                                 const std::string& label, bool resisted, double occupancy_share,
	                                                 double now)
	{
		if (resisted)
		{
			announce_resisted(pending.cast_id, caster_id, victim_id, spell.id, spell.element,
			                  application.direct);
			note_victim(pending, std::format("{} status {} resisted", label, outcome.status_effect_id));
			return;
		}
		const status_effect_definition* status = m_spells.status_of(outcome.status_effect_id);
		if (status == nullptr)
		{
			note_victim(pending, std::format("{} skip status {} not in catalog", label,
			                        outcome.status_effect_id));
			return;
		}
		// A corpse takes no status: damage (ordinal 1) before freeze (ordinal 2), kept per tile by the stable sort.
		const bool alive = victim_player != nullptr ? !victim_player->dead : !victim_npc->dead;
		if (!alive)
		{
			note_victim(pending, std::format("{} skip status {} on a corpse", label,
			                        outcome.status_effect_id));
			return;
		}
		std::vector<active_status>& list =
			victim_player != nullptr ? victim_player->statuses : victim_npc->statuses;
		// A warded target takes no AFFLICTION rider (user, 2026-09-08): same aspect set as the damage, asked
		// here. Boons still land, or a ward would refuse its own renewal.
		const bool affliction = outcome_harms_subject(outcome.kind, !status->positive);
		// No affliction lands on a player still loading the map (HB-0151); boons do. Silent, like a field's refusals.
		if (affliction && victim_player != nullptr && arrival_protected(*victim_player, now))
		{
			note_victim(pending, std::format("{} status {} SKIPPED - arrival grace", label,
			                        outcome.status_effect_id));
			return;
		}
		const double magic_scale = catalog_protection_scale(m_spells, list, spell.aspects);
		if (affliction && protection_blocks_status(magic_scale))
		{
			// Immune, not resisted, and said once per victim per cast (user, 2026-09-08) - the client does not
			// de-duplicate labels. The log still records every ordinal.
			if (pending.announced_immune.insert(victim_id).second)
			{
				announce_immune(pending.cast_id, caster_id, victim_id, spell.id, spell.element,
				                application.direct);
			}
			// Recorded, with the remainder that caused it.
			note_victim(pending, std::format("{} status {} SKIPPED - IMMUNE magic x{:.2f}", label,
			                        outcome.status_effect_id, magic_scale));
			return;
		}
		// The magnitude is grazed; the duration and whether it lands are not (4.4b) - a status is a state.
		const int scaled_magnitude =
			outcome.magnitude_max > 0 ? graze_paid(roll_outcome_magnitude(outcome, pending.caster_stats), occupancy_share) : 0;
		// Floored where authored (spells.md 4.78): a grazed 0 would never tick and would overwrite a live status.
		const int magnitude = landed_status_magnitude(outcome.magnitude_max, scaled_magnitude);
		const int tick_ms = outcome.tick_ms > 0 ? outcome.tick_ms : status->default_tick_ms;
		// Read before, so the record can name an exclusive-slot refusal (4.46) - a bypassed cast gate.
		const status_effect_definition* rival = live_exclusive_rival(list, *status);
		// The chain of command (spells.md 4.74): a cast's chain is the caster, the cast and the spell.
		const status_source source = cast_status_source(pending);
		const status_carrier carrier = victim_player != nullptr ? carrier_of(*victim_player) : carrier_of(*victim_npc);
		const bool applied =
			apply_status(carrier, list, *status, magnitude, outcome.duration_ms, tick_ms, source, now);
		// A status runs its whole cycle on a creature, so it is awake from the landing to the expiry.
		if (victim_npc != nullptr)
		{
			wake_creature(*victim_npc, now, scripts::wake_cause::status_landed);
		}
		// A harmful status is an attack (spells.md 4.77): marks the caster like damage does. Not for creatures.
		if (victim_player != nullptr)
		{
			// HB-0431: a summon's affliction marks its summoner
			note_status_aggression(*victim_player, summoner_standing_in(health_source{caster, source.caster_id}).player,
			                       source, affliction, applied, m_combat.criminal.mutual_combat_window_seconds, now);
		}
		if (applied)
		{
			broadcast_status_effects(victim_id, list, now);
		}
		note_victim(pending, std::format(
			"{} [{}] status {} {} ({} ms)", label, describe_status_source(source), outcome.status_effect_id,
			applied ? "applied"
			        : (rival != nullptr
			               ? std::format("refused - '{}' holds exclusive group {}", rival->internal_name,
			                             status->exclusive_group)
			               : std::string("refused by reapply policy")),
			outcome.duration_ms));
		return;
	}

	void world_runtime::resolve_remove_status_outcome(pending_cast& pending, const scheduled_application& application,
	                                                  const spell_definition& spell, const spell_outcome_def& outcome,
	                                                  client_session* victim_player, npc* victim_npc,
	                                                  std::uint32_t victim_id, std::uint32_t caster_id,
	                                                  const std::string& label, bool resisted, double now)
	{
		// Reads chance_pct since 2026-09-08 (every seeded row authors 100, so this is inert today).
		if (resisted)
		{
			announce_resisted(pending.cast_id, caster_id, victim_id, spell.id, spell.element,
			                  application.direct);
			note_victim(pending, std::format("{} status {} removal resisted", label, outcome.status_effect_id));
			return;
		}
		std::vector<active_status>& list =
			victim_player != nullptr ? victim_player->statuses : victim_npc->statuses;
		const status_carrier carrier = victim_player != nullptr ? carrier_of(*victim_player) : carrier_of(*victim_npc);
		const int status_effect_id = outcome.status_effect_id;
		const auto dispel = [status_effect_id](std::vector<active_status>& carried)
		{
			return erase_status(carried, status_effect_id);
		};
		const bool removed = end_statuses(carrier, list, status_end_reason::dispelled_by_spell, dispel);
		if (removed)
		{
			broadcast_status_effects(victim_id, list, now);
		}
		note_victim(pending, std::format("{} status {} {}", label, outcome.status_effect_id,
		                        removed ? "removed" : "not carried"));
		return;
	}

	bool world_runtime::erase_status(std::vector<active_status>& statuses, int status_effect_id)
	{
		return std::erase_if(statuses, [status_effect_id](const active_status& live)
		                     { return live.status_effect_id == status_effect_id; }) > 0;
	}

	void world_runtime::resolve_restore_pool_outcome(pending_cast& pending, const scheduled_application& application,
	                                                 client_session* caster, const spell_definition& spell,
	                                                 const spell_outcome_def& outcome, client_session* victim_player,
	                                                 npc* victim_npc, std::uint32_t victim_id, std::uint32_t caster_id,
	                                                 const std::string& label, bool resisted, bool on_logical_tile,
	                                                 double now)
	{
		namespace game = hb::shared::game;

		if (resisted)
		{
			announce_resisted(pending.cast_id, caster_id, victim_id, spell.id, spell.element,
			                  application.direct);
			note_victim(pending, std::format("{} restore resisted", label));
			return;
		}
		if (!on_logical_tile)
		{
			// the straddle's other half: the logical tile's application pays in full
			note_victim(pending, std::format("{} skip restore off the logical tile", label));
			return;
		}
		const auto pool = static_cast<game::stat_pool>(outcome.pool);
		// Not grazed: a restore reaches you or it does not.
		const int amount = roll_outcome_magnitude(outcome, pending.caster_stats);
		if (pool == game::stat_pool::hp)
		{
			// hp goes down THE health path; the overlap with the heal kind is deliberate (spells.md 4.38).
			const int hp_before =
				victim_player != nullptr ? victim_player->current_hp : victim_npc->current_hp;
			if (victim_player != nullptr)
			{
				apply_health_delta(*victim_player, amount, health_source{caster, caster_id}, nullptr, now,
				                   damage_delivery::spell);
			}
			else
			{
				apply_health_delta(*victim_npc, amount, health_source{caster, caster_id}, nullptr, now,
				                   damage_delivery::spell);
			}
			const int hp_after =
				victim_player != nullptr ? victim_player->current_hp : victim_npc->current_hp;
			note_victim(pending, std::format("{} restore hp {} (applied {}) {}->{}", label, amount,
			                        hp_after - hp_before, hp_before, hp_after));
			hb::shared::net::spell_hit hit;
			hit.cast_id = pending.cast_id;
			hit.caster_id = caster_id;
			hit.target_id = victim_id;
			hit.spell_id = static_cast<std::uint16_t>(spell.id);
			hit.element = static_cast<std::uint8_t>(spell.element);
			hit.result = static_cast<std::uint8_t>(game::spell_hit_result::landed);
			hit.killed = 0;
			hit.amount = -(hp_after - hp_before); // healing rides as a NEGATIVE amount (4.32)
			broadcast_spell_hit(hit);
			return;
		}
		// MP and SP do not ride spell_hit: it has no pool selector (4.32) and those pools are owner-private.
		// The recipient sees their bar move through vitals_update.
		const int applied = victim_player != nullptr ? apply_pool_delta(*victim_player, pool, amount)
		                                            : apply_pool_delta(*victim_npc, pool, amount);
		note_victim(pending, std::format("{} restore {} {} (applied {})", label, stat_pool_name(outcome.pool),
		                        amount, applied));
		return;
	}

	void world_runtime::resolve_drain_pool_outcome(pending_cast& pending, const scheduled_application& application,
	                                               const spell_definition& spell, const spell_outcome_def& outcome,
	                                               client_session* victim_player, npc* victim_npc,
	                                               std::uint32_t victim_id, std::uint32_t caster_id,
	                                               const std::string& label, bool resisted, double occupancy_share)
	{
		namespace game = hb::shared::game;

		// Stamina Drain (spells.md 4.50 item 5): restore_pool with the sign flipped through apply_pool_delta,
		// but harm, so it grazes and falls off into splash. It spends no hit budget.
		if (resisted)
		{
			announce_resisted(pending.cast_id, caster_id, victim_id, spell.id, spell.element,
			                  application.direct);
			note_victim(pending, std::format("{} drain resisted", label));
			return;
		}
		const auto pool = static_cast<game::stat_pool>(outcome.pool);
		if (pool == game::stat_pool::hp)
		{
			// Unreachable: the validator drops drain on hp, which is damage and needs the damage path.
			note_victim(pending, std::format("{} skip drain on hp - author it as outcome_kind::damage", label));
			return;
		}
		const int rolled = roll_outcome_magnitude(outcome, pending.caster_stats);
		const int splashed = application.direct
			                     ? rolled
			                     : splash_scaled_magnitude(rolled, outcome.splash_damage_pct);
		const int amount = graze_paid(splashed, occupancy_share);
		const int applied = victim_player != nullptr ? apply_pool_delta(*victim_player, pool, -amount)
		                                            : apply_pool_delta(*victim_npc, pool, -amount);
		// No spell_hit, for the restore case's reason: no pool selector, and mp/sp are owner-private.
		note_victim(pending, std::format("{} drain {} {} (applied {}){}", label, stat_pool_name(outcome.pool),
		                        amount, -applied, application.direct ? "" : " SPLASH"));
		return;
	}

	void world_runtime::resolve_teleport_outcome(pending_cast& pending, const scheduled_application& application,
	                                             const spell_definition& spell, client_session* victim_player,
	                                             std::uint32_t victim_id, std::uint32_t caster_id,
	                                             const std::string& label, bool resisted, bool on_logical_tile)
	{
		// Recall (spells.md 4.50 item 6) through recall_player, its only caller since recall_request (0x00B5)
		// was retired on 2026-09-15. A state change: no graze, once, on the logical tile.
		if (resisted)
		{
			announce_resisted(pending.cast_id, caster_id, victim_id, spell.id, spell.element,
			                  application.direct);
			note_victim(pending, std::format("{} teleport resisted", label));
			return;
		}
		if (!on_logical_tile)
		{
			note_victim(pending, std::format("{} skip teleport off the logical tile", label));
			return;
		}
		if (victim_player == nullptr)
		{
			// A creature has no recall point; sending it to the CASTER'S town would invent a destination.
			note_victim(pending, std::format("{} skip teleport on a creature (no recall point)", label));
			return;
		}
		if (jail_locked(*victim_player))
		{
			// HB-0767: a prisoner cannot recall out of the jail.
			send_action_notice(*victim_player, hb::shared::net::notice_code::map_locked);
			note_victim(pending, std::format("{} skip teleport - held in jail", label));
			return;
		}
		// The victim may now be on another map; later beats stay on the cast's map and simply stop finding them.
		const std::int64_t from_map = victim_player->map_id;
		const int from_x = victim_player->entity.tile_x();
		const int from_y = victim_player->entity.tile_y();
		recall_player(*victim_player);
		note_victim(pending, std::format("{} teleport '{}' ({},{}) -> '{}' ({},{})", label, m_maps.label_of(from_map),
		                                 from_x, from_y, m_maps.label_of(victim_player->map_id),
		                                 victim_player->entity.tile_x(), victim_player->entity.tile_y()));
		return;
	}

	void world_runtime::resolve_teleport_to_aim_outcome(pending_cast& pending, client_session& caster,
	                                                    const std::string& label)
	{
		// The tile was judged at the release and again at the resolve; this is the last ask, at the beat itself.
		if (caster.dead || !caster.entered || caster.map_id != pending.map_id)
		{
			note_victim(pending, std::format("{} teleport_to_aim skip - caster is dead or has left the cast's map", label));
			return;
		}
		if (!destination_open(caster, pending.spell, pending.aim_x, pending.aim_y))
		{
			note_victim(pending, std::format("{} teleport_to_aim skip - ({},{}) is no longer a free tile", label,
			                                 pending.aim_x, pending.aim_y));
			return;
		}
		const int from_x = caster.entity.tile_x();
		const int from_y = caster.entity.tile_y();
		map_teleport destination{};
		destination.dest_map_id = pending.map_id;
		destination.dest_x = pending.aim_x;
		destination.dest_y = pending.aim_y;
		if (!perform_warp(caster, destination, warp_landing::exact))
		{
			note_victim(pending, std::format("{} teleport_to_aim skip - the warp refused ({},{})", label, pending.aim_x,
			                                 pending.aim_y));
			return;
		}
		// A step onto a teleport tile that was still sliding is void: the caster is no longer on it.
		caster.teleport_pending = false;
		note_victim(pending, std::format("{} teleport_to_aim '{}' ({},{}) -> ({},{})", label,
		                                 m_maps.label_of(pending.map_id), from_x, from_y, caster.entity.tile_x(),
		                                 caster.entity.tile_y()));
	}

	void world_runtime::resolve_scan_vitals_outcome(pending_cast& pending, const scheduled_application& application,
	                                                client_session& caster, const spell_definition& spell,
	                                                client_session* victim_player, npc* victim_npc,
	                                                std::uint32_t victim_id, std::uint32_t caster_id,
	                                                const std::string& label, bool resisted)
	{
		// Scan (spells.md 4.60): HP and MP of a player or creature, to the caster alone. Resistible, as 1999
		// (Game.cpp:19379-19398); no graze or logical-tile gate, since it is a question.
		if (resisted)
		{
			announce_resisted(pending.cast_id, caster_id, victim_id, spell.id, spell.element,
			                  application.direct);
			note_victim(pending, std::format("{} scan RESISTED", label));
			return;
		}
		const int hp = victim_player != nullptr ? victim_player->current_hp : victim_npc->current_hp;
		const int max_hp = victim_player != nullptr ? victim_player->max_hp : victim_npc->max_hp;
		const int mp = victim_player != nullptr ? victim_player->current_mp : victim_npc->current_mp;
		const int max_mp = victim_player != nullptr ? victim_player->max_mp : victim_npc->max_mp;
		// The name goes raw: server-authored content travels as the internal name.
		const std::string& subject_name =
			victim_player != nullptr ? victim_player->name : victim_npc->internal_name;
		send_scan_result(caster, victim_id, subject_name, hp, max_hp, mp, max_mp);
		note_victim(pending, std::format("{} scan hp {}/{} mp {}/{}", label, hp, max_hp, mp, max_mp));
		return;
	}

	void world_runtime::resolve_damage_durability_outcome(pending_cast& pending,
	                                                      const scheduled_application& application,
	                                                      const spell_definition& spell,
	                                                      const spell_outcome_def& outcome,
	                                                      client_session* victim_player, std::uint32_t victim_id,
	                                                      std::uint32_t caster_id, const std::string& label,
	                                                      bool resisted, bool on_logical_tile)
	{
		// Armor Break (spells.md 4.50 item 31): magnitude is percent of MAXIMUM durability, quantity the piece
		// count. Breaking is wear_item's job (user, 2026-09-08), so four 25% strikes strip a piece.
		if (resisted)
		{
			announce_resisted(pending.cast_id, caster_id, victim_id, spell.id, spell.element,
			                  application.direct);
			note_victim(pending, std::format("{} armor break RESISTED", label));
			return;
		}
		if (victim_player == nullptr)
		{
			// A creature has no worn equipment; noted, not an error (an area break meets both kinds).
			note_victim(pending, std::format("{} skip armor break on a creature (no worn equipment)", label));
			return;
		}
		if (!on_logical_tile)
		{
			// the straddle's other half: durability is a state change, never grazed
			note_victim(pending, std::format("{} skip armor break off the logical tile", label));
			return;
		}
		// Collect, then wear: the pick is over the whole worn set, broken pieces excluded.
		std::vector<hb::shared::net::inventory_item*> worn;
		for (hb::shared::net::inventory_item& item : victim_player->inventory)
		{
			if (item.location == location_equipped && item.max_durability > 0 &&
			    item.current_durability > 0)
			{
				worn.push_back(&item);
			}
		}
		if (worn.empty())
		{
			note_victim(pending, std::format("{} armor break found nothing destructible equipped", label));
			return;
		}
		// Every equipped item type, not just armour: the user said "an attack on players equipped items".
		const int percent = std::clamp(roll_outcome_magnitude(outcome, pending.caster_stats), 0,
		                               static_cast<int>(percent_full));
		// Pieces capped at what is worn; each pick leaves the pool, so they are different items.
		const int wanted = std::max(1, outcome.quantity);
		const int picks = std::min(wanted, static_cast<int>(worn.size()));
		int broke = 0;
		int worn_count = 0;
		for (int pick = 0; pick < picks; ++pick)
		{
			const std::size_t index =
				static_cast<std::size_t>(m_roll.range(0, static_cast<int>(worn.size()) - 1));
			hb::shared::net::inventory_item* piece = worn[index];
			worn.erase(worn.begin() + static_cast<std::ptrdiff_t>(index));
			// At least one point when the percent is non-zero, so cheap gear is not spared by rounding.
			const int amount = std::max(percent > 0 ? 1 : 0,
			                            static_cast<int>(piece->max_durability) * percent /
			                                static_cast<int>(percent_full));
			if (amount <= 0)
			{
				continue;
			}
			// wear_item may unequip but never erases, so the pointer stays valid; an erase must revisit this.
			wear_item(*victim_player, *piece, amount);
			++worn_count;
			if (piece->current_durability == 0)
			{
				++broke;
			}
		}
		note_victim(pending, std::format("{} armor break {}% off {} piece(s), {} broke", label, percent,
		                        worn_count, broke));
		return;
	}

	item_creation world_runtime::spell_item_creation(const pending_cast& pending)
	{
		item_creation creation{.kind = item_origin_kind::spell, .ref = static_cast<std::int64_t>(pending.spell.id)};
		if (pending.kind == caster_kind::player)
		{
			if (const client_session* caster = find_session(pending.caster_id))
			{
				creation.maker = caster->character_id;
			}
		}
		return creation;
	}

	void world_runtime::resolve_create_item_grant_outcome(pending_cast& pending,
	                                                      const scheduled_application& application,
	                                                      const spell_definition& spell,
	                                                      const spell_outcome_def& outcome,
	                                                      client_session* victim_player, std::uint32_t victim_id,
	                                                      std::uint32_t caster_id, const std::string& label,
	                                                      bool resisted, bool on_logical_tile)
	{
		namespace game = hb::shared::game;

		// Only the bag-granting form reaches here; the tile form was placed above the occupant loop.
		if (resisted)
		{
			announce_resisted(pending.cast_id, caster_id, victim_id, spell.id, spell.element,
			                  application.direct);
			note_victim(pending, std::format("{} create_item resisted", label));
			return;
		}
		if (victim_player == nullptr)
		{
			// a creature has no inventory; spilling on the floor would change what the spell means
			note_victim(pending, std::format("{} skip create_item on a creature (no inventory)", label));
			return;
		}
		if (!on_logical_tile)
		{
			note_victim(pending, std::format("{} skip create_item off the logical tile", label));
			return;
		}
		const item_definition* def = m_items.definition_of(outcome.item_id);
		if (def == nullptr)
		{
			note_victim(pending, std::format("{} skip create_item {} not in the item catalog", label,
			                        outcome.item_id));
			return;
		}
		if (refuse_owned_limit(*victim_player, *def, 0, outcome.quantity)) // HB-0843
		{
			note_victim(pending, std::format("{} skip create_item '{}' - past a unique group", label, def->item_name));
			return;
		}
		// A grant that does not fit whole is refused whole (a shop buy trims to fit instead); spilling would
		// overrule an entity target. Also gated at release before the mana is spent (handle_spell_release).
		if (bag_intake_of(*victim_player, *def, outcome.quantity).accepted < outcome.quantity)
		{
			send_action_notice(*victim_player, hb::shared::net::notice_code::inventory_full);
			note_victim(pending, std::format("{} skip create_item '{}' x{} - bag full ({}/{} slots)", label,
			                        def->item_name, outcome.quantity, bag_slots_used(*victim_player),
			                        m_ground.inventory_max));
			return;
		}
		write_unit unit = atomic_unit(unit_item_grant);
		item_identity identity;
		identity.creation = spell_item_creation(pending); // HB-0885
		const bag_mark before = mark_bag(*victim_player); // HB-0845: a refused grant leaves the bag
		const int granted = grant_item(*victim_player, *def, outcome.quantity, def->max_durability, m_item_ids,
		                               unix_time::now_unix_seconds(), unit, item_origin::granted, false, 0, std::nullopt,
		                               identity);
		ledger_mint(unit, bag_of(victim_player->character_id), def->id, granted, ledger_source::spell); // HB-0887
		undo_bag_on_refusal(unit, *victim_player, before);
		enqueue_player_unit(victim_player->character_id, std::move(unit));
		if (granted > 0)
		{
			send_inventory_snapshot(*victim_player);
		}
		note_victim(pending, std::format("{} create_item '{}' x{} (granted {})", label, def->item_name,
		                        outcome.quantity, granted));
		// Audited at info: an item from nothing leaves no other trace.
		log::info("spell audit: '{}' (character {}) CREATED {}x '{}' via '{}' cast {}",
		          victim_player->name, victim_player->character_id, granted, def->item_name,
		          spell.spell_name, pending.cast_id);
		return;
	}
} // namespace hb::server
