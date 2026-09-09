#include "spell_service.h"

#include "shared/db/cell_readers.h"
#include "shared/game/localization.h"
#include "shared/game/spell.h"
#include "shared/net/protocol.h"
#include "shared/util/log.h"
#include "shared/util/self_test.h"

#include <algorithm>
#include <map>
#include <unordered_set>
#include <utility>

namespace hb::server
{

// max_strike_count RESTATES the wire's beat cap rather than including it into the header (the same trade
// max_beat_offset_ms makes for the u16 offset field: spell_service.h is included by every service and the
// protocol header is not cheap). This is what keeps the restatement honest - one strike is one beat, so a
// count the wire cannot carry is a count that cannot be drawn, and if either number ever moves the build
// stops here instead of silently truncating a volley.
static_assert(max_strike_count == static_cast<int>(hb::shared::net::max_spell_beats),
              "max_strike_count must equal hb::shared::net::max_spell_beats - each strike is one beat");
// AND THE CORRIDOR SPLASH'S CEILING, restated in the header for the same reason and pinned here for the
// same one. A step's splash square is (2r + 1)^2 tiles and a corridor walks many steps, so a square that
// alone exceeds the whole beat schedule is a footprint no cast could ever draw - the point past which an
// authoring typo stops being a wide spell and starts being a stalled world loop.
static_assert((2 * max_line_splash_radius + 1) * (2 * max_line_splash_radius + 1) <=
                  static_cast<int>(hb::shared::net::max_spell_beats),
              "max_line_splash_radius must keep one step's splash square inside the beat schedule");
static_assert((2 * (max_line_splash_radius + 1) + 1) * (2 * (max_line_splash_radius + 1) + 1) >
                  static_cast<int>(hb::shared::net::max_spell_beats),
              "max_line_splash_radius must be the LARGEST such radius, or the ceiling is arbitrary");

namespace
{

using hb::shared::db::cell_int;
using hb::shared::db::cell_real;
using hb::shared::db::cell_text;

namespace game = hb::shared::game;

} // namespace

// The BOOT VALIDATOR for one outcome row - declared in spell_service.h, which carries the full note on
// what it is for and why it is a public static rather than the file-static it used to be (the conditional
// `none` rule below is the reason: nothing could pin it while it was unreachable).
std::string_view spell_service::outcome_fault(const spell_outcome_def& outcome)
{
	namespace game = hb::shared::game;

	switch (static_cast<game::outcome_kind>(outcome.kind))
	{
	case game::outcome_kind::none:
		// CONDITIONAL, AND THE CONDITION IS THE PICTURE (spells.md 4.50 item 4). A `none` row applies
		// nothing by definition - that is the whole of its meaning - so the only question left is whether
		// it still DRAWS. One that does is a purely cosmetic outcome, which is exactly what Celebrating
		// Light is and the only shape the engine can express it in; one that does not is a row with no
		// effect and no picture, which is the "silent nothing" this validator exists to turn into a
		// warning. See spell_service.h's cosmetic_outcome_draws for the full reasoning, and do not
		// re-tighten this to the unconditional "kind 'none' does nothing" it used to be.
		if (!cosmetic_outcome_draws(outcome.beat_mode))
		{
			return "kind 'none' with emits_beats 0 applies nothing and draws nothing";
		}
		return {};
	case game::outcome_kind::damage:
	case game::outcome_kind::heal:
		if (outcome.magnitude_max <= 0)
		{
			return "a damage/heal outcome with no magnitude";
		}
		return {};
	case game::outcome_kind::apply_status:
		if (outcome.status_effect_id == 0)
		{
			return "apply_status without a status_effect_id";
		}
		// ZERO IS NOW A DURATION - it means INDEFINITE (user, 2026-09-08: Invisibility "doesn't expire.
		// It is indefinite"). It used to be refused here as "no duration" because apply_status dropped it,
		// so the two agreed; both changed together and this comment is the record of why the validator
		// loosened. A NEGATIVE duration is still nonsense and still refused: it is not "longer" and it is
		// not "indefinite", it is an authoring mistake that would otherwise land as an expiry in the past.
		//
		// AN INDEFINITE STATUS IS ONLY SAFE TO AUTHOR BECAUSE SOMETHING ELSE CAN END IT. Nothing here can
		// check that - the ender may be a break column on the status row, a remove_status outcome on some
		// other spell, or simply logging out (statuses are never persisted) - so this validator does not
		// pretend to. What it must not do is refuse the shape outright.
		if (outcome.duration_ms < 0)
		{
			return "apply_status with a negative duration_ms (0 means indefinite; below 0 means nothing)";
		}
		return {};
	case game::outcome_kind::remove_status:
		if (outcome.status_effect_id == 0)
		{
			return "remove_status without a status_effect_id";
		}
		return {};
	case game::outcome_kind::restore_pool:
	case game::outcome_kind::drain_pool:
		// THE POOL SELECTOR IS MANDATORY for these two and only these two. A row that leaves it at the
		// column default names no vital, so it would move nothing at cast time while looking authored -
		// which is exactly the silent nothing this validator exists to turn into a boot warning.
		switch (static_cast<game::stat_pool>(outcome.pool))
		{
		case game::stat_pool::none:
			return "restore_pool/drain_pool without a pool (spell_outcomes.pool is still 0)";
		case game::stat_pool::hp:
			// --- AND HP IS A RESTORE-ONLY POOL (spells.md 4.50 item 5) ---
			//
			// A restore into hp is a DELIBERATE REDUNDANCY against outcome_kind::heal (4.38) and both
			// spellings end in the same apply_health_delta call, so nothing is lost by allowing it.
			// A DRAIN out of hp is not the mirror of that: it is DAMAGE, and damage is a whole path
			// this kind does not have - mitigation, the graze, the resist readout, the criminal brand,
			// experience, the kill, the corpse. Routing it through the pool helper instead would be a
			// second way to take hp off a player that kills nobody and brands nothing, which is the one
			// thing the shared damage funnel exists to prevent.
			//
			// Refused here rather than repaired, because there is no honest repair: the author meant
			// `damage` and the row has to say so. Nothing is seeded on this kind today, so this
			// tightening cannot break live content - it only stops the first Stamina Drain sibling that
			// reaches for the wrong pool.
			if (static_cast<game::outcome_kind>(outcome.kind) == game::outcome_kind::drain_pool)
			{
				return "drain_pool on the hp pool is DAMAGE - author it as outcome_kind::damage, which "
				       "carries mitigation, the brand, experience and the kill path";
			}
			break;
		case game::stat_pool::mp:
		case game::stat_pool::sp:
			break;
		default:
			return "restore_pool/drain_pool names an unknown pool code";
		}
		if (outcome.magnitude_max <= 0)
		{
			return "a restore_pool/drain_pool outcome with no magnitude";
		}
		return {};
	case game::outcome_kind::create_item:
		if (outcome.item_id == 0)
		{
			return "create_item without an item_id";
		}
		if (outcome.quantity <= 0)
		{
			return "create_item without a quantity";
		}
		return {};
	case game::outcome_kind::summon:
		if (outcome.creature_id == 0)
		{
			return "summon without a creature_id";
		}
		return {};
	case game::outcome_kind::steal_ground_item:
		// NOTHING ON THE ROW TO GET WRONG (Possession, #26). It names no item and no quantity - it takes
		// whatever the TOP of the tile happens to be, which is the whole spell - and its only column is the
		// target, which decides which tiles are reached and is checked for every kind alike.
		//
		// NO chance_pct GATE EITHER: it resolves above the occupant loop where the per-target roll is not
		// taken, so a row authoring one is authoring something that is never read. That is worth a comment
		// rather than a refusal, because a dropped row would cost the spell entirely and the stray column
		// costs nothing.
		return {};
	case game::outcome_kind::damage_durability:
		// ARMOR BREAK'S TWO NUMBERS ARE BOTH MANDATORY, and each alone makes the outcome a silent nothing:
		// no percentage wears nothing off, and no quantity picks no pieces to wear it off. Both are exactly
		// the authored-but-inert shape (bug 0018) this validator exists to catch at boot.
		if (outcome.magnitude_max <= 0)
		{
			return "damage_durability with no magnitude - it is the PERCENT OF MAXIMUM durability taken "
			       "off each piece, so a row without one wears nothing";
		}
		if (outcome.quantity <= 0)
		{
			return "damage_durability without a quantity - it is HOW MANY worn pieces are picked, so a "
			       "row without one shatters nothing";
		}
		return {};
	case game::outcome_kind::satiate_hunger:
		return "satiate_hunger is an ITEM outcome - no spell feeds you";
	case game::outcome_kind::place_field:
		// --- THE FIELD GATE, HALF OF IT (ground_fields.md 7 / 9; hard rule 9: invalid authored data is
		// logged and DISABLED, never silently accepted) ---
		//
		// This half is everything answerable from the row alone. The other half - that the referenced
		// payload set exists and that its rows use a target a field can honour - needs every set to have
		// been read first, so it runs as a second pass once outcomes_by_set is built.
		//
		// ALL FOUR ARE MANDATORY BECAUSE EACH ONE ALONE MAKES THE FIELD A SILENT NOTHING: no shape places
		// no cells, no duration places cells that die on the tick they were born, no cadence places cells
		// that never fire, and no payload set places a hazard that does nothing to anyone standing in it.
		// Every one of those looks like an authored, working spell from the table.
		if (!is_known_field_shape(outcome.field_shape))
		{
			return "place_field names an unknown field_shape (1 = rect, 2 = wall)";
		}
		if (outcome.field_shape == field_shape_none)
		{
			return "place_field with field_shape 0 - it would place no cells at all";
		}
		if (outcome.field_width <= 0)
		{
			return "place_field with no field_width (it is a FULL tile count, not a half-extent)";
		}
		if (outcome.field_shape == field_shape_rect && outcome.field_height <= 0)
		{
			return "place_field rect with no field_height (a wall leaves it unread; a rect may not)";
		}
		if (outcome.duration_ms <= 0)
		{
			return "place_field without a duration_ms - the field's LIFETIME lives on this row, never on "
			       "spells.duration_ms (retired by world.db 0093)";
		}
		if (outcome.tick_ms <= 0)
		{
			return "place_field without a tick_ms - a field that never ticks harms nobody";
		}
		if (outcome.field_outcome_set_id == 0)
		{
			return "place_field without a field_outcome_set_id - nothing to apply at its cells";
		}
		return {};
	case game::outcome_kind::teleport:
		// NOTHING TO CHECK ON THE ROW. A teleport's destination is not authored anywhere - Recall (#12)
		// sends the subject to a random spawn point of their own faction-home town, which the server
		// derives from the subject's faction (spells.md 4.50 item 6). The day a spell teleports somewhere
		// AUTHORED, the destination becomes columns and this is where their absence is caught.
		return {};
	case game::outcome_kind::resurrect:
	case game::outcome_kind::scan_vitals:
		// Both read or restore state the row does not parameterize: a resurrection's hp share is a server
		// rule and a scan returns whatever the target happens to have. `chance_pct` is the only column
		// either one reads and it defaults to a legal 100, so there is no shape a row can get wrong.
		return {};
	default:
		return "unknown outcome kind";
	}
}

namespace
{

using hb::shared::db::cell_int;
using hb::shared::db::cell_real;
using hb::shared::db::cell_text;

namespace game = hb::shared::game;

// --- THE SECOND HALF OF THE FIELD GATE: is one row legal INSIDE a field's payload set? ---
//
// A field applies its payload set at each CELL, as if that cell were the aim, once per tick for the
// field's whole life. That is a fundamentally different context from a cast, and three things stop
// meaning what they mean on a cast row:
//
//   THE CASTER-CENTRED AND ENTITY TARGETS have no anchor. A field has no caster standing anywhere near
//   it (they may have logged out) and no named target; `caster`, `target_entity`, `area_around_caster`
//   and `line_caster_to_target` all resolve against something that does not exist here, so a row using
//   one would either resolve nothing or resolve somewhere arbitrary. Only `target_tile` (the cell) and
//   `area_around_target` (a square around the cell) are expressible.
//
//   create_item IS AN ITEM DUPLICATION VECTOR, and this refusal is the one gate not in the plan's list
//   (added here, reported to the PM). A 5x5 Cloud Kill is 25 cells ticking 30 times: a create_item
//   payload would drop 750 items on the ground from one cast. Every other create_item path in this
//   server fires ONCE per cast; nothing about "grant an item" survives being made periodic, and the
//   failure is an economy fault rather than a wrong number.
//
//   place_field INSIDE A FIELD is a field that re-places itself every tick, forever. Refused for the
//   obvious reason.
//
// Returns the reason the row cannot serve as a field payload, or an empty view when it can.
[[nodiscard]] std::string_view field_payload_fault(const spell_outcome_def& outcome)
{
	switch (static_cast<game::outcome_target>(outcome.target))
	{
	case game::outcome_target::target_tile:
	case game::outcome_target::area_around_target:
		break;
	default:
		return "a field payload row may only target target_tile or area_around_target - a field has no "
		       "caster and no named target to anchor anything else against";
	}
	switch (static_cast<game::outcome_kind>(outcome.kind))
	{
	case game::outcome_kind::create_item:
		return "a field payload row may not create_item - a 5x5 field ticking 30 times would drop 750 "
		       "items from one cast";
	case game::outcome_kind::place_field:
		return "a field payload row may not place_field - a field that re-places itself every tick never "
		       "ends";
	// --- AND THE FOUR RESOLVERS OF 4.50, REFUSED THE DAY THEY WERE BUILT ---
	//
	// Each of these WOULD have been silently inert - the field tick's own switch has a `default:` that
	// does nothing - and inert-but-accepted is precisely the authored-but-unreachable shape (bug 0018)
	// that this whole validator exists to turn into a boot warning. Refusing them says WHY at boot,
	// which is the difference between "we thought about it" and "nobody noticed".
	case game::outcome_kind::summon:
		// The create_item argument, only worse. A 5x5 Cloud Kill is 25 cells ticking 30 times: a summon
		// payload is 750 CREATURES from one cast, each with AI, pathfinding and a wire presence. The
		// per-caster cap would not save it either - a field has no caster once it is placed.
		return "a field payload row may not summon - a 5x5 field ticking 30 times would conjure 750 "
		       "creatures, and a placed field has no caster to charge them against";
	case game::outcome_kind::resurrect:
		// A resurrection is a QUESTION PUT BY SOMEBODY, and the answer names them. A field has no caster
		// standing anywhere near it (they may have logged out - spells.md 4.59), so there is nobody for
		// the offer to come from and nobody for the raised player to have accepted.
		return "a field payload row may not resurrect - it is a request from a CASTER, and a placed field "
		       "has none";
	case game::outcome_kind::scan_vitals:
		// Same missing anchor from the other direction: a scan answers the CASTER ALONE, and a field has
		// no caster to answer. It would also re-answer every tick for the whole life of the field.
		return "a field payload row may not scan_vitals - the answer goes to the CASTER alone and a placed "
		       "field has none";
	case game::outcome_kind::teleport:
		// The recall destination is derived from the SUBJECT, so unlike the three above this one would
		// actually work - and that is why it needs a decision rather than an accident. A hazard that
		// recalls whoever stands in it is a "trap" nobody has designed, and it removes its own victims on
		// the first tick, so 29 of its 30 ticks are dead weight. Refused until somebody means it.
		return "a field payload row may not teleport - a hazard that recalls whoever enters it is a "
		       "mechanic nobody has designed, not a side effect to fall into";
	case game::outcome_kind::steal_ground_item:
		// THE MISSING ANCHOR AGAIN, and this one would also be an item-laundering vector. A theft names a
		// TAKER - the caster, whose bag the item lands in - and a placed field has none, so there is nobody
		// for the loot to go to. Even given one, a 5x5 field ticking 30 times is a tile-vacuum that would
		// strip every ground item in its square within one tick and then re-check 749 more times.
		return "a field payload row may not steal_ground_item - the item goes into the CASTER's bag and a "
		       "placed field has none";
	case game::outcome_kind::damage_durability:
		// THE ONE REFUSAL HERE THAT IS PURELY ABOUT CADENCE. It has an anchor (whoever is standing in the
		// field) and it would work - which is exactly why it needs a decision. A 30-second field ticking a
		// quarter of maximum durability off three pieces per tick destroys a full set of equipment in a
		// second and a half. If a durability hazard is ever wanted it wants its own, much smaller, per-tick
		// number - not this row reused at a cadence it was written without.
		return "a field payload row may not damage_durability - a per-tick 25% would destroy a full set of "
		       "equipment in the first second of the field";
	default:
		return {};
	}
}

} // namespace

bool spell_service::load(hb::shared::db::database& world)
{
	m_spells.clear();
	m_by_name.clear();
	m_statuses.clear();
	m_outcome_sets.clear();

	// the status catalog first - an outcome referencing a status that is not here is a dangling row, and
	// SQLite's foreign key already forbids it, so this is only ever a completeness check for the resolver.
	//
	// SELECT * rather than a named column list: naming a column a not-yet-migrated world.db lacks makes
	// the whole statement fail, which would empty the catalog rather than lose one field. The cost of that
	// tolerance is that an ABSENT column is indistinguishable from a zero at the call site - so the three
	// aura columns are checked for PRESENCE on the first row and named individually in a boot warning,
	// because "every shield grants +0 defence" is precisely the silent nothing bug 0018 is about.
	bool status_columns_checked = false;
	for (const hb::shared::db::row& record : world.select("status_effects", {}, {}))
	{
		if (!status_columns_checked)
		{
			status_columns_checked = true;
			// PROTECTION IS NOT IN THIS LIST because it is no longer a column on this table - it moved to
			// status_effect_damage_modifiers, whose absence is handled where that table is read.
			//
			// `disguises_factions` and `masks_identity` ARE in it even though this server never reads
			// either column into a status_effect_definition and never acts on the flags: the client does,
			// through the status cache row, and this warning is the only thing in the system that catches
			// a world.db which missed the migration. A column nothing on THIS side reads is exactly the
			// one whose absence would otherwise be silent.
			// `cast_success_modifier_pct` IS NOT IN IT ANY MORE, and that is the one deliberate omission:
			// world.db 0106 removed every consumer of that column, so nothing anywhere reads it and its
			// absence can no longer break anything. Warning about a column with no reader would train the
			// eye to skip this line, which is the one thing this warning cannot afford.
			for (const char* column :
			     {"defense_bonus", "display_id", "speed_modifier_factor", "breaks_on_damage",
			      "jumbles_chat", "hides_from_enemies", "inverts_movement", "disguises_factions",
			      "masks_identity", "breaks_on_cast", "breaks_on_attack"})
			{
				if (record.find(column) == record.end())
				{
					log::warning("spells: world.db status_effects has no '{}' column - every status reads "
					             "it as its default and whatever it drives is inert until the migration "
					             "that adds it is applied (defense_bonus / display_id / "
					             "speed_modifier_factor: spells.md 4.39; breaks_on_damage: world.db 0096, "
					             "spells.md 4.50 item 15; jumbles_chat / hides_from_enemies / "
					             "inverts_movement: world.db 0101, spells.md 4.50 "
					             "items 22, 20, 27; disguises_factions: world.db 0103, spells.md 4.50 "
					             "items 25-26; masks_identity: world.db 0106 - without it Illusion is "
					             "only a faction lie and never redraws anyone; breaks_on_cast / "
					             "breaks_on_attack: world.db 0104 - without them an INDEFINITE status can "
					             "never be ended by its own carrier)",
					             column);
				}
			}
		}
		status_effect_definition status;
		status.id = static_cast<int>(cell_int(record, "id"));
		status.internal_name = cell_text(record, "internal_name");
		status.positive = cell_int(record, "positive") != 0;
		status.exclusive_group = static_cast<int>(cell_int(record, "exclusive_group"));
		status.reapply_policy = static_cast<int>(cell_int(record, "reapply_policy"));
		status.max_stacks = std::max(1, static_cast<int>(cell_int(record, "max_stacks")));
		status.default_tick_ms = static_cast<int>(cell_int(record, "default_tick_ms"));
		status.blocks_move = cell_int(record, "blocks_move") != 0;
		status.blocks_attack = cell_int(record, "blocks_attack") != 0;
		status.blocks_cast = cell_int(record, "blocks_cast") != 0;
		status.blocks_pickup = cell_int(record, "blocks_pickup") != 0;
		// world.db 0096. UNLIKE THE FOUR GATES ABOVE THIS IS NOT AN ACTION GATE - it says the status ends
		// when its carrier is hurt, and it is read on the damage path rather than at any action. An absent
		// column reads 0 = unbreakable, which is the safe direction: every hold seeded before 0096 keeps
		// running to its stated expiry instead of silently never landing.
		status.breaks_on_damage = cell_int(record, "breaks_on_damage") != 0;
		// world.db 0104. THE SAME KIND OF COLUMN AS THE ONE ABOVE and not an action gate either: they say
		// the status ends when its carrier ACTS, and they are read at the two action sites rather than in
		// status_gates. An absent column reads 0 = "acting ends nothing", which is the pre-migration
		// behaviour and so the safe direction - the same argument breaks_on_damage makes.
		status.breaks_on_cast = cell_int(record, "breaks_on_cast") != 0;
		status.breaks_on_attack = cell_int(record, "breaks_on_attack") != 0;
		// world.db 0101 - the system-spell columns (spells.md 4.50 items 20, 22, 27). Every one of them
		// reads as its default on an unmigrated world, and every default is the pre-migration behaviour:
		// no jumble, nobody hidden, nobody reversed. cell_int on an absent column yields 0, which is the
		// neutral value for all of them - unlike the FACTOR columns below, none of these has a neutral
		// value that is not its type's zero, so none needs a presence test to be safe.
		//
		// `cast_success_modifier_pct` WAS THE FOURTH AND IS DELIBERATELY NOT READ. world.db 0106 left it
		// with no author (see status_effect_definition for the whole argument); the column stays in the
		// schema as a future capability and every consumer of it was removed with 0106.
		status.jumbles_chat = cell_int(record, "jumbles_chat") != 0;
		status.hides_from_enemies = cell_int(record, "hides_from_enemies") != 0;
		status.inverts_movement = cell_int(record, "inverts_movement") != 0;
		// THE FACTOR COLUMNS, AND THE ONE THING THAT MUST NOT BE SHORTENED HERE. A factor's safe value is
		// 1.0 but an absent column reads as 0.0, which is an infinite action time for speed and "deals
		// nothing" for damage - so PRESENCE is tested and a missing column is repaired to normal rather
		// than trusted. This is the trap world.db 0078 removed from the protections by inverting them, and
		// it lands here instead because a factor's neutral value simply is not its type's zero. It cannot
		// be inverted away: see hb::shared::game::speed_modifier_factor_normal.
		const auto factor_or_normal = [&record](const char* column, double normal) -> double
		{
			return record.find(column) != record.end() ? cell_real(record, column) : normal;
		};
		const double authored_speed =
			factor_or_normal("speed_modifier_factor", game::speed_modifier_factor_normal);
		status.speed_modifier_factor = std::max(authored_speed, game::speed_modifier_factor_floor);
		if (authored_speed < game::speed_modifier_factor_floor)
		{
			// world.db CHECKs > 0, but a database older than that CHECK can hold a 0 or a negative, and a
			// factor of 0 is a division by zero in status_gates one call later. Clamped and said out loud:
			// an immobilised entity is blocks_move / blocks_attack, never a speed factor of nothing.
			log::warning("spells: status '{}' (id {}) authors speed_modifier_factor {} - clamped to {}. A "
			             "factor at or below zero is an infinite action time, not immobility; use "
			             "blocks_move / blocks_attack for that (design/plans/spells.md 4.39)",
			             status.internal_name, status.id, authored_speed, status.speed_modifier_factor);
		}
		// NEITHER PROTECTION NOR THE DAMAGE FACTOR IS READ HERE, and that is not an omission: both moved off
		// this table into status_effect_damage_modifiers, which is read once after this loop closes.
		status.damage_floor_hp = static_cast<int>(cell_int(record, "damage_floor_hp"));
		status.defense_bonus = static_cast<int>(cell_int(record, "defense_bonus"));
		status.display_id = cell_text(record, "display_id");
		m_statuses.emplace(status.id, std::move(status));
	}

	// THE PER-ASPECT DAMAGE MODIFIERS (world.db 0078's status_effect_damage_modifiers). A CHILD TABLE
	// rather than a column per aspect, so a new element costs an enum value and a seed row - see
	// shared/game/damage.h. Read AFTER the statuses because each row attaches to one of them.
	//
	// TOLERANT OF THE TABLE NOT EXISTING AT ALL: on a world.db older than 0078 the select prepares nothing
	// and yields no rows, so every status keeps the defaults - no protection anywhere. That is exactly what
	// an unmigrated world SHOULD mean, and it is the safe direction: the failure is "protections do
	// nothing", never "everything is immune". This is the property the 0078 inversion bought and it is
	// worth not throwing away by treating an empty table as an error.
	std::size_t dropped_modifiers = 0;
	for (const hb::shared::db::row& record : world.select("status_effect_damage_modifiers", {}, {}))
	{
		const auto owner = m_statuses.find(static_cast<int>(cell_int(record, "status_effect_id")));
		if (owner == m_statuses.end())
		{
			// a modifier for a status that is not in the catalog resolves nothing; SQLite's foreign key
			// already forbids it, so this is a completeness check rather than an expected path.
			++dropped_modifiers;
			continue;
		}
		status_effect_definition::damage_modifier modifier;
		const int aspect = static_cast<int>(cell_int(record, "damage_type"));
		if (aspect <= static_cast<int>(game::damage_type::none))
		{
			// `none` is reserved and is never a modifier row - a row on it would silently match nothing,
			// which is worse than being told the row is junk.
			++dropped_modifiers;
			continue;
		}
		modifier.aspect = static_cast<game::damage_type>(aspect);
		// CLAMPED, because an out-of-range value is authoring rather than a schema fault and the bound can
		// be older than the row. Above 100 is not "more immune than immune": it would flip the sign of the
		// scale and HEAL what it was hit by, and this clamp is the only thing standing between an authored
		// 150 and that. Said out loud, because a silent clamp is authored content that looks wired and is
		// not - design/bugs/0018's shape exactly.
		const int authored_protection = static_cast<int>(cell_int(record, "protection_pct"));
		modifier.protection_pct = std::clamp(authored_protection, game::magic_protection_pct_none,
		                                     game::magic_protection_pct_immune);
		if (authored_protection != modifier.protection_pct)
		{
			log::warning("spells: status '{}' (id {}) authors protection_pct {} on damage type {} - clamped "
			             "to {}. Only PROTECTION is implemented ({}..{}); above {} would amplify the hit "
			             "instead of blunting it (design/plans/spells.md 4.39)",
			             owner->second.internal_name, owner->second.id, authored_protection, aspect,
			             modifier.protection_pct, game::magic_protection_pct_none,
			             game::magic_protection_pct_immune, game::magic_protection_pct_immune);
		}
		// validated here and READ by world_runtime's status_damage_output_scale (spell_service.h). No row
		// seeds anything but 1.0 yet, so the read composes to exactly normal today. Zero is legal and means
		// "deals nothing", so only a NEGATIVE factor is an authoring error worth a line.
		const double authored_factor = record.find("damage_modifier_factor") != record.end()
			                               ? cell_real(record, "damage_modifier_factor")
			                               : game::damage_modifier_factor_normal;
		modifier.damage_modifier_factor = std::max(authored_factor, game::damage_modifier_factor_floor);
		if (authored_factor < game::damage_modifier_factor_floor)
		{
			log::warning("spells: status '{}' (id {}) authors damage_modifier_factor {} on damage type {} - "
			             "clamped to {}. A negative factor would heal what it hits",
			             owner->second.internal_name, owner->second.id, authored_factor, aspect,
			             modifier.damage_modifier_factor);
		}
		owner->second.damage_modifiers.push_back(modifier);
	}
	if (dropped_modifiers > 0)
	{
		log::warning("spells: dropped {} status damage modifier row(s) - an unknown status_effect_id or a "
		             "damage_type of none. Neither can resolve to anything at hit time",
		             dropped_modifiers);
	}

	// the outcome rows, grouped by set. Sorted by (ordinal, id) so the apply ORDER is deterministic and
	// matches the order a reader of the table sees - the ordinal is not unique (rows in one roll_group
	// deliberately share one), so the id is the tie-break.
	std::map<int, std::vector<spell_outcome_def>> outcomes_by_set;
	std::size_t dropped_outcomes = 0;
	bool outcome_columns_checked = false;
	for (const hb::shared::db::row& record : world.select("spell_outcomes", {}, {}))
	{
		// PRESENCE, NOT VALUE - the same check the status columns above need, and for the same reason: this
		// is a SELECT *, so a column the migration has not added yet is simply absent from the row and
		// cell_int reads it as 0. For emits_beats a 0 means "never drawn", so trusting the reader on an
		// unmigrated world.db would make EVERY spell in the catalogue invisible at once. Checked on the
		// first row only; a table's column set does not vary between its rows.
		if (!outcome_columns_checked)
		{
			outcome_columns_checked = true;
			if (record.find("emits_beats") == record.end())
			{
				log::warning("spells: world.db spell_outcomes has no 'emits_beats' column - every outcome "
				             "draws one beat PER TILE (the visible default), so a splash authored to be "
				             "unseen still draws and an area spell authored to draw once still draws once "
				             "per tile, until world.db migration 0063 is applied "
				             "(design/plans/spells.md 4.42)");
			}
			// THE MULTI-STRIKE PAIR, named as a pair because they are only meaningful together and an
			// absent one of them is not recoverable from the other. Unlike emits_beats this fallback is
			// SILENT IN PLAY - 1 strike over a scatter of 0 is exactly what every row did before the
			// columns existed - so the only symptom of an unmigrated world.db is that the four spells 4.49
			// names keep their single-point shape. That is a fault you can stare at without seeing it,
			// which is precisely why it is said once at boot.
			if (record.find("strike_count") == record.end() ||
			    record.find("scatter_radius") == record.end())
			{
				log::warning("spells: world.db spell_outcomes has no 'strike_count' / 'scatter_radius' "
				             "columns - every outcome resolves as ONE strike at its aim with no scatter "
				             "(exactly the pre-multi-strike behaviour), so a spell authored as a volley "
				             "lands as a single point until world.db migration 0072 is applied "
				             "(design/plans/spells.md 4.48)");
			}
			// THE AUTHORED STAGGER, named separately from the pair above because its absence has a
			// DIFFERENT symptom and the two would otherwise be diagnosed as one fault. Without 0072 a
			// volley lands as a single point; without this column the volley is there but arrives all at
			// once, which is the thing the user reported and is exactly what the derived stagger did
			// (spell_outcome_def::strike_step_ms for why derived was not enough). Silent in play again,
			// so again it is said once at boot.
			if (record.find("strike_step_ms") == record.end())
			{
				log::warning("spells: world.db spell_outcomes has no 'strike_step_ms' column - every "
				             "volley keeps the DERIVED stagger, so its strikes are spread only by their "
				             "own distance from the caster and a tight scatter lands them within one "
				             "beat of each other, until world.db migration 0073 is applied "
				             "(design/plans/spells.md 4.48)");
			}
			// THE SPLASH PERCENTAGE. Named separately again, and its absent-symptom is the loudest of the
			// four to describe and the quietest to see: EVERY tile of every damage outcome pays the full
			// roll, which is exactly the state the column exists to end ("rolled 8 grazed 8 paid 8" on a
			// neighbour tile). Nothing looks broken - spells simply hit harder over their whole area than
			// the table says they should - so it is said once at boot rather than left to be noticed.
			if (record.find("splash_damage_pct") == record.end())
			{
				log::warning("spells: world.db spell_outcomes has no 'splash_damage_pct' column - every "
				             "tile of a damage outcome pays the FULL roll, with no direct-versus-splash "
				             "falloff at all (exactly the pre-splash behaviour), until world.db migration "
				             "0084 is applied");
			}
			// THE GROUND-FIELD COLUMNS (migration 0093). Named as a group because they are only meaningful
			// together and no one of them is recoverable from the others. Absent reads as the reader's own
			// 0, which IS "not a field" - so unlike emits_beats or splash_damage_pct this fallback moves
			// nothing at all, and the ONLY symptom is that a place_field row is dropped by the validator
			// below for having no shape. That drop is already loud; this names the cause rather than
			// leaving someone to read "place_field with field_shape 0" and go looking for a bad seed.
			if (record.find("field_shape") == record.end())
			{
				log::warning("spells: world.db spell_outcomes has no 'field_shape' / 'field_width' / "
				             "'field_height' / 'field_group' / 'field_outcome_set_id' columns - NO SPELL "
				             "CAN PLACE A PERSISTENT GROUND FIELD, and every place_field row is dropped as "
				             "shapeless, until world.db migration 0093 is applied "
				             "(design/plans/ground_fields.md)");
			}
		}
		spell_outcome_def outcome;
		outcome.id = static_cast<int>(cell_int(record, "id"));
		outcome.ordinal = static_cast<int>(cell_int(record, "ordinal"));
		outcome.kind = static_cast<int>(cell_int(record, "kind"));
		outcome.target = static_cast<int>(cell_int(record, "target"));
		outcome.pool = static_cast<int>(cell_int(record, "pool")); // migration 0058; 0 = none
		outcome.radius = static_cast<int>(cell_int(record, "radius"));
		outcome.chance_pct = static_cast<int>(cell_int(record, "chance_pct"));
		outcome.roll_group = static_cast<int>(cell_int(record, "roll_group"));
		outcome.roll_weight = static_cast<int>(cell_int(record, "roll_weight"));
		outcome.magnitude_min = static_cast<int>(cell_int(record, "magnitude_min"));
		outcome.magnitude_max = static_cast<int>(cell_int(record, "magnitude_max"));
		outcome.magnitude_bonus = static_cast<int>(cell_int(record, "magnitude_bonus"));
		outcome.scale_stat = static_cast<int>(cell_int(record, "scale_stat"));
		outcome.scale_floor = static_cast<int>(cell_int(record, "scale_floor"));
		outcome.scale_percent_per = cell_real(record, "scale_percent_per");
		outcome.duration_ms = static_cast<int>(cell_int(record, "duration_ms"));
		outcome.tick_ms = static_cast<int>(cell_int(record, "tick_ms"));
		outcome.item_id = static_cast<int>(cell_int(record, "item_id"));                 // NULL reads as 0
		outcome.status_effect_id = static_cast<int>(cell_int(record, "status_effect_id")); // NULL reads as 0
		outcome.creature_id = static_cast<int>(cell_int(record, "creature_id"));           // NULL reads as 0
		outcome.quantity = std::max(1, static_cast<int>(cell_int(record, "quantity")));
		outcome.grants_experience = cell_int(record, "grants_experience") != 0;
		// migration 0063, widened from a flag to three modes by 0069 and to four by `direct_only`
		// (2026-09-08). ABSENT reads as DRAWN PER TILE, never as hidden - the fallback is deliberately the
		// noisy side of the fault (spells.md 4.42), and the boot warning above names the column once.
		//
		// AN UNKNOWN VALUE IS REPAIRED, NOT TRUSTED, and it is the one direction this column can be got
		// wrong from the DATA side: the mode set is closed, so a 4 is either authoring or a world.db whose
		// data has run ahead of this binary. Trusting it would fall through to "not per_tile" in the
		// resolver and make the outcome invisible, which is the failure mode 4.42 exists to avoid. The
		// repair goes to per_tile - too much drawing, said out loud - and names the outcome, because
		// unlike the absent column this is one row's fault and the row number is what fixes it.
		//
		// AND THAT REPAIR IS WHY THE BINARY LEADS THE MIGRATION, not the other way round. `emits_beats`
		// carries no value CHECK since 0069 (it is `>= 0`), so a row authored at 3 loads clean against an
		// OLD binary, is repaired to per_tile, and draws exactly the picture the new mode exists to
		// replace - plus one warning per boot. A world.db seeded onto `direct_only` therefore wants this
		// binary already deployed; the reverse order is merely a no-op, never a broken spell.
		const bool has_beat_mode = record.find("emits_beats") != record.end();
		const int authored_beat_mode =
			has_beat_mode ? static_cast<int>(cell_int(record, "emits_beats")) : beat_mode_per_tile;
		outcome.beat_mode = is_known_beat_mode(authored_beat_mode) ? authored_beat_mode : beat_mode_per_tile;
		if (outcome.beat_mode != authored_beat_mode)
		{
			log::warning("spells: outcome {} authors emits_beats {} which is not a known beat mode "
			             "({} = none, {} = per tile, {} = one beat at the aim, {} = direct tiles only) - "
			             "drawn per tile (design/plans/spells.md 4.42)",
			             outcome.id, authored_beat_mode, beat_mode_none, beat_mode_per_tile,
			             beat_mode_single_at_aim, beat_mode_direct_only);
		}

		// --- MULTI-STRIKE (migration 0072; spells.md 4.48) ---
		//
		// ABSENT reads as the single point, and here that IS the reader's own 0 for scatter_radius - the
		// one place in this loader where the fallback and the zero coincide, so no presence test is needed
		// to tell them apart. strike_count is different: 0 would mean "no strikes at all", which is not a
		// behaviour the resolver has, so it is floored at 1 whether it came from an absent column or from
		// a row the CHECK has not seen.
		//
		// THE CEILING IS SAID OUT LOUD, like beat_step_ms's. The schema's CHECK is a lower bound only
		// (>= 1), by the convention 0058 set and 0069 confirmed, so an authored 10000 is legal SQL - and
		// it would schedule 10000 strikes' worth of applications on one cast while the wire could draw at
		// most max_strike_count of them. Clamping without a word would be a spell that quietly resolves a
		// different volley from the one in the table.
		const bool has_strike_count = record.find("strike_count") != record.end();
		const int authored_strike_count =
			has_strike_count ? static_cast<int>(cell_int(record, "strike_count")) : strike_count_single;
		outcome.strike_count = std::clamp(authored_strike_count, strike_count_single, max_strike_count);
		if (authored_strike_count != outcome.strike_count)
		{
			log::warning("spells: outcome {} authors strike_count {} - clamped to {}. Each strike is one "
			             "beat and one spell_cast_resolved carries at most {} of them, so a larger count "
			             "cannot be drawn however it resolves (design/plans/spells.md 4.48)",
			             outcome.id, authored_strike_count, outcome.strike_count, max_strike_count);
		}
		// NO UPPER CLAMP ON THE SCATTER, deliberately, and the asymmetry with strike_count is the point: a
		// wide scatter costs nothing to resolve (it multiplies no list - the count does that) and its
		// strikes are bounds-checked against the map like any other tile, so an absurd value degrades to
		// "most of the strikes fell off the map", which the resolution record names per cast. Inventing a
		// ceiling here would be inventing a maximum spell size with no decision behind it.
		//
		// STILL TRUE NOW THE DAMAGE BOX IS max(scatter_radius, radius) rather than the scatter alone (PM,
		// 2026-09-07). The box only ever BOUNDS the per-strike splash, so widening it cannot push the tile
		// count past count x (2 x radius + 1)^2 - the ceiling `radius` already carried on every area
		// outcome in the table. The scatter remains the one number here that multiplies nothing.
		outcome.scatter_radius =
			std::max(scatter_radius_none, static_cast<int>(cell_int(record, "scatter_radius")));
		// THE AUTHORED STAGGER. Absent reads as the reader's own 0, which IS the fallback - the same
		// coincidence scatter_radius relies on - so no presence test is needed here and the boot warning
		// above carries the diagnosis.
		//
		// CLAMPED TO THE WIRE'S CEILING for the same reason beat_step_ms is: the sum of the ramp and the
		// stagger becomes a u16 offset_ms, and a single step larger than the whole field cannot describe
		// any schedule at all. The resolver clamps the SUM as well - a legal step can still overflow once
		// it is multiplied by the strike index - and says so in the resolution record.
		const int authored_strike_step_ms = static_cast<int>(cell_int(record, "strike_step_ms"));
		outcome.strike_step_ms = std::clamp(authored_strike_step_ms, strike_step_none_ms, max_beat_offset_ms);
		if (authored_strike_step_ms != outcome.strike_step_ms)
		{
			log::warning("spells: outcome {} authors strike_step_ms {} - clamped to {}. A beat offset "
			             "rides the wire as a u16, so a single strike's step cannot exceed the whole "
			             "field (design/plans/spells.md 4.48)",
			             outcome.id, authored_strike_step_ms, outcome.strike_step_ms);
		}
		// A CORRIDOR HAS NO ANCHOR TO SCATTER AROUND, so multi-strike on a line target is repaired rather
		// than resolved. The strikes would REPLACE the corridor's footprint - the damage box is the whole
		// damaged area - which silently turns a line spell into a blob centred on its aim. Repaired,
		// not dropped: the row's damage and its corridor are still exactly what the table says, and only
		// the pair that cannot be honoured is taken off it.
		if (is_multi_strike(outcome) &&
		    outcome.target == static_cast<int>(game::outcome_target::line_caster_to_target))
		{
			log::warning("spells: outcome {} authors strike_count {} / scatter_radius {} on a "
			             "line_caster_to_target - multi-strike scatters around ONE anchor point and a "
			             "corridor has none, so the pair is ignored and the row keeps its corridor "
			             "(design/plans/spells.md 4.48)",
			             outcome.id, outcome.strike_count, outcome.scatter_radius);
			outcome.strike_count = strike_count_single;
			outcome.scatter_radius = scatter_radius_none;
			// AND THE STAGGER WITH THEM. It is the rhythm BETWEEN strikes, so on a row that has been
			// repaired back to one strike it can only describe a delay before a single event - which is a
			// different feature nobody authored. Left set, it would silently push a corridor's whole
			// schedule later. The hit cap is NOT stripped: a corridor is one strike and the cap is exactly
			// as meaningful there as anywhere else (it is the one shape where it binds today).
			outcome.strike_step_ms = strike_step_none_ms;
		}
		// THE CORRIDOR SPLASH'S CEILING, applied only where the column means a corridor splash. A radius
		// on an AREA row costs (2r + 1)^2 tiles once; on a corridor it costs that at EVERY step, and the
		// schema's only bound is `radius >= 0` - so this is the shape where a fat-fingered extra digit
		// stops being a wide spell and becomes a world loop that does not come back. Clamped rather than
		// dropped, because the row's damage and its corridor are still exactly what the table says and
		// only the one number that cannot be honoured is brought back into range.
		if (outcome.target == static_cast<int>(game::outcome_target::line_caster_to_target))
		{
			const int authored_line_splash = outcome.radius;
			outcome.radius = std::clamp(authored_line_splash, line_splash_none, max_line_splash_radius);
			if (authored_line_splash != outcome.radius)
			{
				log::warning("spells: outcome {} authors radius {} on a line_caster_to_target - clamped "
				             "to {}. A corridor pays a splash square at every step, so one square larger "
				             "than the whole beat schedule is a footprint no cast could draw "
				             "(design/plans/spells.md 4.50)",
				             outcome.id, authored_line_splash, outcome.radius);
			}
		}

		// --- THE SPLASH PERCENTAGE (migration 0084; user, 2026-09-07) ---
		//
		// ABSENT MUST NOT READ AS THE READER'S OWN 0, which is why this one needs a presence test where
		// scatter_radius and strike_step_ms did not: 0 is a legitimate authoring here and means "damage
		// the impact tile alone", the exact OPPOSITE of the pre-column behaviour. Trusting cell_int on an
		// unmigrated world.db would silently strip the splash off every area spell in the catalogue at
		// once - the same shape of fault as emits_beats reading 0 as "never drawn". The fallback is 100,
		// the identity, so an unmigrated database resolves byte-for-byte as it did.
		//
		// CLAMPED AS WELL AS DEFAULTED, because the schema's CHECK is the second gate and not the only
		// one (the boot validator is the third, by the convention 0058 set). A percentage outside 0..100
		// is authoring nonsense rather than a stronger splash: above 100 a "splash" tile would hit harder
		// than the impact it splashed from, which inverts the whole rule, and below 0 it would heal.
		const bool has_splash_damage_pct = record.find("splash_damage_pct") != record.end();
		const int authored_splash_damage_pct =
			has_splash_damage_pct ? static_cast<int>(cell_int(record, "splash_damage_pct"))
			                      : splash_damage_pct_fallback;
		outcome.splash_damage_pct =
			std::clamp(authored_splash_damage_pct, splash_damage_pct_none, splash_damage_pct_full);
		if (authored_splash_damage_pct != outcome.splash_damage_pct)
		{
			log::warning("spells: outcome {} authors splash_damage_pct {} - clamped to {}. A splash pays a "
			             "percentage of the impact tile's own roll, so the range is {}..{} and nothing "
			             "outside it describes a falloff",
			             outcome.id, authored_splash_damage_pct, outcome.splash_damage_pct,
			             splash_damage_pct_none, splash_damage_pct_full);
		}

		// --- PERSISTENT GROUND FIELDS (migration 0093; ground_fields.md 7) ---
		//
		// Read UNCLAMPED and floored at 0 only. There is no per-column ceiling to apply: the bound that
		// matters is on the PRODUCT (how many cells reach the wire) and it is enforced at placement, where
		// the shape is known and a truncation can be described. What is worth saying at BOOT is that a row
		// authors more cells than a placement will ever lay - the placer's own note says it happened, but
		// only when someone actually casts the spell, and a footprint that is quietly two thirds of what
		// the table says is precisely the fault that never gets reported.
		//
		// field_shape is NOT range-checked here beyond the read: an unknown value is caught by the
		// validator below, which DROPS the row. Repairing it to `rect` (the direction emits_beats and
		// splash_damage_pct fall) would be wrong here - those two are presentation and arithmetic with a
		// safe neutral value, whereas guessing a field's SHAPE lays real hazard cells in tiles nobody
		// authored. A shapeless field is dropped, not guessed at.
		outcome.field_shape = static_cast<int>(cell_int(record, "field_shape"));
		outcome.field_width = std::max(0, static_cast<int>(cell_int(record, "field_width")));
		outcome.field_height = std::max(0, static_cast<int>(cell_int(record, "field_height")));
		outcome.field_group = std::max(0, static_cast<int>(cell_int(record, "field_group")));
		// NULL reads as 0, which is the "no payload set" the validator refuses on a place_field row.
		outcome.field_outcome_set_id = static_cast<int>(cell_int(record, "field_outcome_set_id"));
		if (outcome.field_shape != field_shape_none)
		{
			// A WALL IS A LINE, so its cell count is its width alone; a rect is the product. Computed the
			// way the placer computes it, so the warning cannot promise a size the placer does not lay.
			const int authored_cells = outcome.field_shape == field_shape_wall
			                               ? outcome.field_width
			                               : outcome.field_width * outcome.field_height;
			if (authored_cells > max_field_cells)
			{
				log::warning("spells: outcome {} authors a {} field of {} cell(s) - placement stops at {}, "
				             "so the field will be TRUNCATED to the first {} tiles it reaches and will not "
				             "be the shape this row describes. Every cell is its own wire message "
				             "(design/plans/ground_fields.md 9)",
				             outcome.id, outcome.field_shape == field_shape_wall ? "wall" : "rect",
				             authored_cells, max_field_cells, max_field_cells);
			}
		}

		const std::string_view fault = outcome_fault(outcome);
		if (!fault.empty())
		{
			log::warning("spells: outcome {} (set {}, ordinal {}) dropped - {}", outcome.id,
			             cell_int(record, "set_id"), outcome.ordinal, fault);
			++dropped_outcomes;
			continue;
		}
		if (outcome.status_effect_id != 0 && m_statuses.find(outcome.status_effect_id) == m_statuses.end())
		{
			log::warning("spells: outcome {} names status_effect {} which is not in the catalog - dropped",
			             outcome.id, outcome.status_effect_id);
			++dropped_outcomes;
			continue;
		}
		outcomes_by_set[static_cast<int>(cell_int(record, "set_id"))].push_back(std::move(outcome));
	}
	// --- THE FIELD GATE'S SECOND HALF: does each place_field row's PAYLOAD SET hold up? ---
	//
	// A SEPARATE PASS BECAUSE IT IS A CROSS-SET QUESTION. outcome_fault() sees one row at a time and
	// cannot answer "does set 41 exist and is every row in it legal for a field", because set 41 may not
	// have been read yet when the place_field row naming it goes past. Only here is every set known.
	//
	// THE PLACEMENT ROW IS DROPPED, NOT THE PAYLOAD. The payload rows are legal outcomes in their own
	// right - they might also be some other spell's ordinary outcome set - so the invalid thing is the
	// REFERENCE, and dropping the reference is what disables the field. Hard rule 9: logged and disabled,
	// never silently accepted, and never resolved wrong.
	// READ-ONLY FIRST, THEN ERASE, and the split is not tidiness: a place_field row may name its OWN set
	// as its payload (an authoring mistake, and one field_payload_fault would catch - it holds a
	// place_field row). Deciding and erasing in one std::erase_if would have the predicate reading the
	// very vector remove_if is shuffling. Collecting the ids first makes the self-reference case a plain
	// refusal instead of undefined behaviour.
	{
		std::unordered_set<int> drop_ids;
		for (const auto& [set_id, list] : outcomes_by_set)
		{
			for (const spell_outcome_def& outcome : list)
			{
				if (static_cast<game::outcome_kind>(outcome.kind) != game::outcome_kind::place_field)
				{
					continue;
				}
				const auto payload = outcomes_by_set.find(outcome.field_outcome_set_id);
				if (payload == outcomes_by_set.end() || payload->second.empty())
				{
					log::warning("spells: outcome {} (set {}) dropped - place_field names field outcome set "
					             "{} which has no surviving rows, so the field would burn for its whole "
					             "life and do nothing to anyone standing in it",
					             outcome.id, set_id, outcome.field_outcome_set_id);
					drop_ids.insert(outcome.id);
					continue;
				}
				for (const spell_outcome_def& row : payload->second)
				{
					const std::string_view payload_fault = field_payload_fault(row);
					if (!payload_fault.empty())
					{
						log::warning("spells: outcome {} (set {}) dropped - its field payload set {} holds "
						             "outcome {} (kind {}, target {}) which is not usable as a field "
						             "payload: {}",
						             outcome.id, set_id, outcome.field_outcome_set_id, row.id, row.kind,
						             row.target, payload_fault);
						drop_ids.insert(outcome.id);
						break;
					}
				}
			}
		}
		for (auto& [set_id, list] : outcomes_by_set)
		{
			const std::size_t before = list.size();
			std::erase_if(list, [&drop_ids](const spell_outcome_def& outcome)
			              { return drop_ids.contains(outcome.id); });
			dropped_outcomes += before - list.size();
		}
	}

	for (auto& [set_id, list] : outcomes_by_set)
	{
		std::sort(list.begin(), list.end(), [](const spell_outcome_def& a, const spell_outcome_def& b)
		{
			return a.ordinal != b.ordinal ? a.ordinal < b.ordinal : a.id < b.id;
		});
		// THE WEIGHTED PICK-ONE, checked as a GROUP rather than per row - the one shape the row-at-a-time
		// validator above cannot see. A non-zero roll_group whose members all carry roll_weight 0 can never
		// pick a winner, so every one of its outcomes is silently skipped at cast time; the rows are
		// individually legal (the CHECK allows 0) and only the group is wrong. Rows are KEPT - dropping them
		// would not make the spell work either - and the fault is named at boot instead.
		std::map<int, int> group_weight;
		for (const spell_outcome_def& outcome : list)
		{
			if (outcome.roll_group != 0)
			{
				group_weight[outcome.roll_group] += std::max(0, outcome.roll_weight);
			}
		}
		for (const auto& [group, weight] : group_weight)
		{
			if (weight <= 0)
			{
				log::warning("spells: outcome set {} roll_group {} has no positive roll_weight - none of its "
				             "outcomes can ever be picked",
				             set_id, group);
			}
		}
	}

	bool spell_columns_checked = false;
	for (const hb::shared::db::row& record : world.select("spells", {}, {}))
	{
		// PRESENCE, NOT VALUE - the same first-row check the status and outcome columns above need, and for
		// the same reason: this is a SELECT *, so a column the migration has not added yet is simply absent
		// and cell_int reads it as 0. A 0 beat_step_ms is a LEGAL authoring choice (no ramp at all), so the
		// reader cannot tell "not migrated" from "authored flat" - which would silently collapse every
		// spell's schedule to one instant and take the sweep out of Blizzard without a word.
		if (!spell_columns_checked)
		{
			spell_columns_checked = true;
			if (record.find("beat_step_ms") == record.end())
			{
				log::warning("spells: world.db spells has no 'beat_step_ms' column - every spell keeps the "
				             "OLD {} ms/tile ramp, so bolts stay slow and Blizzard's picture stays compressed "
				             "until world.db migration 0066 is applied (design/plans/spells.md 4.45)",
				             spell_beat_step_fallback_ms);
			}
			// THE PER-STRIKE HIT CAP. Absent reads as UNCAPPED, which is what every row authors today, so
			// unlike beat_step_ms this one cannot change a number by being missing - it can only fail to
			// hold one down. Said at boot anyway, because a spell seeded to cap its drops at 2 and quietly
			// running uncapped is a damage figure nobody can explain from the table.
			if (record.find("max_hits_per_target_per_strike") == record.end())
			{
				log::warning("spells: world.db spells has no 'max_hits_per_target_per_strike' column - one "
				             "strike may hit one target as many times as its own footprint covers them, "
				             "bounded only by the two cast-wide caps, until world.db migration 0073 is "
				             "applied");
			}
		}
		spell_definition spell;
		spell.id = static_cast<int>(cell_int(record, "id"));
		spell.spell_name = cell_text(record, "spell_name");
		spell.display_id = cell_text(record, "display_id");
		spell.outcome_set_id = static_cast<int>(cell_int(record, "outcome_set_id")); // NULL reads as 0
		spell.behaviour = static_cast<int>(cell_int(record, "behaviour"));
		spell.target_kind = static_cast<int>(cell_int(record, "target_kind"));
		spell.area_shape = static_cast<int>(cell_int(record, "area_shape"));
		spell.element = static_cast<int>(cell_int(record, "element"));
		spell.category = static_cast<int>(cell_int(record, "category"));
		spell.required_int = static_cast<int>(cell_int(record, "required_int"));
		spell.required_level = static_cast<int>(cell_int(record, "required_level"));
		// THE FIRST REQUIREMENT THAT IS NEITHER INT NOR LEVEL (world.db 0096; spells.md 4.50 item 8).
		// Resurrection is INT 100 AND SPIRIT 200 by the user's own instruction, overriding Magic.cfg's
		// INT 0. ABSENT READS AS 0, which is "no spirit requirement" - the safe direction on an
		// unmigrated world.db, and exactly what all 34 shipped rows mean. No boot warning is raised for
		// its absence for that reason: unlike beat_step_ms, a missing column here cannot change a number,
		// it can only fail to hold a gate that nothing yet authors.
		spell.required_spirit = static_cast<int>(cell_int(record, "required_spirit"));
		spell.mana_cost = static_cast<int>(cell_int(record, "mana_cost"));
		spell.circle = static_cast<int>(cell_int(record, "circle"));
		spell.learnable = cell_int(record, "learnable") != 0;
		spell.buyable = cell_int(record, "buyable") != 0;
		spell.learn_cost = static_cast<int>(cell_int(record, "learn_cost"));
		spell.cast_ms = static_cast<int>(cell_int(record, "cast_ms"));
		spell.cooldown_ms = static_cast<int>(cell_int(record, "cooldown_ms"));
		// `spells.duration_ms` IS NOT READ. It is retired by world.db 0093 - the lifetime of a field lives
		// on the place_field OUTCOME row, not on the spell (spell_definition's comment says why). The
		// column is still in the table and reads 0 on all 34 rows; leaving the read in would be the one
		// way it silently comes back.
		// THE BEAT RAMP (migration 0066). An ABSENT column falls back to the 1999 cadence rather than to the
		// reader's 0, because 0 means "no ramp" here and would be indistinguishable from an unmigrated
		// database; the boot warning above names the column once. A PRESENT value is clamped, because the
		// schema deliberately carries no upper-bound CHECK (the same reason as magic_damage_pct: adding one
		// to an existing column needs a table rebuild) - so this clamp is the only thing standing between an
		// authored typo and a schedule the wire cannot state.
		const bool has_beat_step = record.find("beat_step_ms") != record.end();
		const int authored_beat_step_ms = has_beat_step
			                                  ? static_cast<int>(cell_int(record, "beat_step_ms"))
			                                  : spell_beat_step_fallback_ms;
		spell.beat_step_ms = std::clamp(authored_beat_step_ms, 0, max_beat_offset_ms);
		if (authored_beat_step_ms != spell.beat_step_ms)
		{
			log::warning("spells: '{}' (id {}) authors beat_step_ms {} - clamped to {}. The ramp rides the "
			             "wire as spell_beat.offset_ms, a u16, so a step outside 0..{} cannot describe even "
			             "a one-tile schedule (design/plans/spells.md 4.45)",
			             spell.spell_name, spell.id, authored_beat_step_ms, spell.beat_step_ms,
			             max_beat_offset_ms);
		}
		// THE CAST-RANGE FLOOR, applied at load so every gate downstream reads one already-floored number.
		// A spell reaches at least as far as the player can see; the column stays meaningful for a spell
		// deliberately shorter than that. See hb::shared::game::spell_view_range_tiles - and note that
		// cache_service.cpp floors the CLIENT'S copy with the same constant, because a gate and a book
		// that disagree about range is the same fault a live mana edit produced on 2026-09-06.
		spell.cast_range_tiles = std::max(static_cast<int>(cell_int(record, "cast_range_tiles")),
		                                  hb::shared::game::spell_view_range_tiles);
		spell.area_x_tiles = static_cast<int>(cell_int(record, "area_x_tiles"));
		spell.area_y_tiles = static_cast<int>(cell_int(record, "area_y_tiles"));
		spell.line_start_tiles = static_cast<int>(cell_int(record, "line_start_tiles"));
		spell.line_length_tiles = static_cast<int>(cell_int(record, "line_length_tiles"));
		spell.line_width_tiles = static_cast<int>(cell_int(record, "line_width_tiles"));
		spell.tick_count = std::max(1, static_cast<int>(cell_int(record, "tick_count")));
		spell.tick_interval_ms = static_cast<int>(cell_int(record, "tick_interval_ms"));
		spell.hits_per_tick = std::max(1, static_cast<int>(cell_int(record, "hits_per_tick")));
		spell.max_hits_per_target_per_tick =
			static_cast<int>(cell_int(record, "max_hits_per_target_per_tick"));
		spell.max_hits_per_target_total = static_cast<int>(cell_int(record, "max_hits_per_target_total"));
		// migration 0073. 0 = uncapped, exactly as its two siblings above; floored rather than clamped,
		// because a cap larger than one strike's footprint simply never binds and no ceiling here would
		// mean anything.
		spell.max_hits_per_target_per_strike = std::max(
			hits_per_strike_uncapped, static_cast<int>(cell_int(record, "max_hits_per_target_per_strike")));
		spell.retarget_each_tick = cell_int(record, "retarget_each_tick") != 0;
		spell.can_target_self = cell_int(record, "can_target_self") != 0;
		spell.can_target_friendly = cell_int(record, "can_target_friendly") != 0;
		spell.can_target_enemy = cell_int(record, "can_target_enemy") != 0;
		spell.requires_wand = cell_int(record, "requires_wand") != 0;
		// world.db 0081, AND THIS READ IS WHY THE COLUMN IS NO LONGER THE BUG 0018 PATTERN. It was
		// migrated, seeded on eleven rows and shipped to nothing: the whole tree contained exactly one
		// mention of it, a comment. An absent column reads 0 - REFUSED - which is both the column's own
		// DEFAULT and the safe direction, so a world.db older than 0081 simply keeps the pre-0081 rule
		// that every offensive spell is refused in a no-damage zone.
		spell.castable_in_no_damage_zone = cell_int(record, "castable_in_no_damage_zone") != 0;

		if (spell.spell_name.empty())
		{
			log::warning("spells: id {} has no internal name - skipped", spell.id);
			continue;
		}
		const auto set = outcomes_by_set.find(spell.outcome_set_id);
		if (set != outcomes_by_set.end())
		{
			spell.outcomes = set->second;
		}
		else if (spell.outcome_set_id != 0)
		{
			log::warning("spells: '{}' names outcome set {} which has no surviving rows - it will cast nothing",
			             spell.spell_name, spell.outcome_set_id);
		}
		// An `unimplemented` behaviour is deliberately KEPT rather than dropped: it is a legitimate seeded
		// state (the cast gate refuses it, the book greys it), and dropping it would hide the spell from
		// the client cache and make an authored-but-unbuilt spell invisible instead of visibly disabled.
		if (spell.behaviour == static_cast<int>(game::spell_behaviour::unimplemented))
		{
			log::info("spells: '{}' (id {}) has no resolver yet - castable = no", spell.spell_name, spell.id);
		}
		// HARD RULE 9 FOR THE ZONE EXEMPTION (spells.md 4.57). The user chose an AUTHORED flag over a
		// derived one and named the cost out loud: an authored flag can disagree with the outcomes it
		// summarises, where a derived one could not. So the loader SAYS SO AND DISABLES NOTHING - the
		// author may well have meant it, and a boot warning that silently flipped a seeded value would be
		// the loader overruling the table.
		//
		// TWO SHAPES ARE "DAMAGING", because the user named damage over time explicitly: an
		// outcome_kind::damage row, and an apply_status rider that ticks on a status the catalogue marks
		// as an affliction (poison and, when it lands, burn). A status with no tick or a positive one is
		// not a damage source however long it lasts.
		if (spell.castable_in_no_damage_zone)
		{
			for (const spell_outcome_def& outcome : spell.outcomes)
			{
				const auto kind = static_cast<game::outcome_kind>(outcome.kind);
				bool damaging = kind == game::outcome_kind::damage;
				if (!damaging && kind == game::outcome_kind::apply_status && outcome.tick_ms > 0)
				{
					const auto rider = m_statuses.find(outcome.status_effect_id);
					damaging = rider != m_statuses.end() && !rider->second.positive;
				}
				if (damaging)
				{
					log::warning("spells: '{}' (id {}) is flagged castable_in_no_damage_zone yet outcome {} "
					             "({}) deals damage - it will be castable inside a safe zone. Left AS "
					             "AUTHORED: the flag is the ruling, not the outcome set (spells.md 4.57)",
					             spell.spell_name, spell.id, outcome.id,
					             kind == game::outcome_kind::damage ? "damage" : "a damaging status rider");
					break;
				}
			}
		}
		m_by_name.emplace(spell.spell_name, spell.id);
		m_spells.emplace(spell.id, std::move(spell));
	}

	// --- THE ASPECT FOREST AND EVERY SPELL'S CLOSURE (world.db 0111; design/plans/spells.md 4.63) ---
	//
	// READ AFTER THE SPELLS because `spell_aspects` attaches to one of them, exactly as the damage
	// modifiers attach to a status and are read after the status catalogue.
	//
	// TOLERANT OF BOTH TABLES BEING ABSENT, by the same rule and for the same reason as
	// status_effect_damage_modifiers above: on a world.db older than 0111 the selects prepare nothing and
	// yield no rows, every spell keeps the cast_aspect_floor() default of {magic}, and that is precisely
	// the behaviour the game had before the forest existed. The failure direction is "the forest does
	// nothing", never "every spell is suddenly electric".
	std::size_t dropped_aspects = 0;
	for (const hb::shared::db::row& record : world.select("aspects", {}, {}))
	{
		const int id = static_cast<int>(cell_int(record, "id"));
		if (id <= static_cast<int>(game::damage_type::none))
		{
			// `none` is reserved everywhere in this schema and is never a row; a code at or below it names
			// no aspect a pass could carry, so the node would sit in the forest matching nothing.
			++dropped_aspects;
			continue;
		}
		aspect_node node;
		node.internal_name = cell_text(record, "internal_name");
		// NULL READS AS 0 AND 0 IS A ROOT, and the coincidence with damage_type::none is correct rather
		// than lucky: an aspect whose parent is "none" has no parent.
		node.parent_id = static_cast<int>(cell_int(record, "parent_id"));
		m_aspects.emplace(id, std::move(node));
	}
	if (dropped_aspects > 0)
	{
		log::warning("spells: dropped {} aspect row(s) with an id at or below 'none' - a code of 0 names no "
		             "aspect a damage pass could carry",
		             dropped_aspects);
	}
	// THE CYCLE CHECK, RUN ONCE OVER THE TABLE rather than once per spell. A cycle is a property of the
	// FOREST, so this is where it can be named; the closure walk below is depth-bounded anyway and would
	// merely terminate quietly. SQLite refuses self-parenting with a CHECK but cannot express "no cycles",
	// which is the whole reason both halves exist.
	for (const auto& [id, node] : m_aspects)
	{
		int current = node.parent_id;
		int depth = 0;
		bool dangling = false;
		while (current > static_cast<int>(game::damage_type::none) && depth < max_aspect_parent_depth)
		{
			const auto parent = m_aspects.find(current);
			if (parent == m_aspects.end())
			{
				dangling = true;
				break;
			}
			current = parent->second.parent_id;
			++depth;
		}
		if (dangling)
		{
			log::warning("spells: aspect '{}' (id {}) names a parent chain reaching id {}, which is not in "
			             "the forest - the ancestors past it are lost, so a modifier row on one of them "
			             "will not catch this aspect. SQLite's foreign key should have refused this",
			             node.internal_name, id, current);
		}
		else if (depth >= max_aspect_parent_depth)
		{
			log::warning("spells: aspect '{}' (id {}) has a parent chain deeper than {} - either the forest "
			             "grew past what this loader walks, or aspects.parent_id holds a CYCLE. The walk is "
			             "bounded so this cannot hang the boot, but the ancestors past the bound are not "
			             "carried (design/plans/spells.md 4.63)",
			             node.internal_name, id, max_aspect_parent_depth);
		}
	}

	// WHAT EACH SPELL DECLARES - one row per spell today, and many-to-many by construction, so this is a
	// list per spell rather than a single value. The CLOSURE of it is what gets stored.
	std::unordered_map<int, std::vector<int>> declared_by_spell;
	std::size_t dropped_spell_aspects = 0;
	for (const hb::shared::db::row& record : world.select("spell_aspects", {}, {}))
	{
		const int spell_id = static_cast<int>(cell_int(record, "spell_id"));
		const int aspect_id = static_cast<int>(cell_int(record, "aspect_id"));
		if (m_spells.find(spell_id) == m_spells.end())
		{
			// a declaration for a spell that is not in the catalog carries nothing; SQLite's foreign key
			// already forbids it, so this is a completeness check rather than an expected path.
			++dropped_spell_aspects;
			continue;
		}
		if (m_aspects.find(aspect_id) == m_aspects.end())
		{
			// AND AN ASPECT THE FOREST DOES NOT HOLD IS DROPPED RATHER THAN CARRIED, which is the one
			// judgement call in this block. Carrying it would put a code with no parent into the set, so a
			// modifier row on its element would silently stop matching - a protection that works for five
			// spells and not the sixth. Dropping it means the spell falls back to {magic}, which is the
			// same safe direction the whole block takes.
			++dropped_spell_aspects;
			continue;
		}
		declared_by_spell[spell_id].push_back(aspect_id);
	}
	if (dropped_spell_aspects > 0)
	{
		log::warning("spells: dropped {} spell_aspects row(s) - an unknown spell_id, or an aspect_id the "
		             "forest does not hold. Neither can resolve to anything at hit time",
		             dropped_spell_aspects);
	}
	const std::vector<int> nothing_declared;
	std::size_t spells_with_aspects = 0;
	for (auto& [spell_id, spell] : m_spells)
	{
		const auto declared = declared_by_spell.find(spell_id);
		const std::vector<int>& list =
			declared != declared_by_spell.end() ? declared->second : nothing_declared;
		// COMPUTED ONCE, HERE, AND NEVER AGAIN. This is the whole of the forest's cost: after this line no
		// damage path walks a parent, asks the database, or does anything but a membership test.
		spell.aspects = aspect_closure(m_aspects, list);
		if (!list.empty())
		{
			++spells_with_aspects;
		}
		// A DECLARED ASPECT THAT DID NOT SURVIVE THE CLOSURE means the set overflowed, which cannot happen
		// on any seeded row (the deepest set is three of eight) and would silently narrow a protection if
		// it ever did. Said out loud rather than left to be discovered as a ward that stopped working.
		for (const int aspect_id : list)
		{
			if (!spell.aspects.contains(static_cast<game::damage_type>(aspect_id)))
			{
				log::warning("spells: '{}' (id {}) declares aspect {} but the pass set is full at {} - the "
				             "aspect is NOT carried and a modifier row keyed on it will not catch this "
				             "spell (hb::shared::game::max_pass_aspects)",
				             spell.spell_name, spell.id, aspect_id, game::max_pass_aspects);
			}
		}
	}
	if (m_aspects.empty())
	{
		log::warning("spells: world.db has no aspect forest - every spell carries {{magic}} alone, exactly "
		             "as it did before world.db 0111, and a modifier row on any other aspect is unreachable "
		             "until that migration is applied (design/plans/spells.md 4.63)");
	}
	else
	{
		log::info("spells: aspect forest holds {} node(s); {} of {} spell(s) declare one, and every cast "
		          "carries {{magic}} on top of its closure",
		          m_aspects.size(), spells_with_aspects, m_spells.size());
	}

	// KEEP EVERY SET, not just the ones a spell claimed. A field's payload set is deliberately owned by no
	// spell - it is named by a place_field ROW - so it would otherwise be dropped on the floor here along
	// with the loader's local. Moved rather than copied: `outcomes_by_set` is not read again below.
	for (auto& [set_id, list] : outcomes_by_set)
	{
		m_outcome_sets.emplace(set_id, std::move(list));
	}

	// attach the localized text from the UNIFIED localization table, routing only the 'spell' namespace
	// (the item/effect/creature/... rows belong to their own loaders). Keys are '<identifier>.<entity>.
	// <field>' and internal names carry no dots, so the key splits at its first + last dot.
	namespace loc = game::localization;
	std::size_t strings = 0;
	for (const hb::shared::db::row& record : world.select("localization", {}, {}))
	{
		const std::string key = cell_text(record, "key");
		const std::size_t first = key.find('.');
		const std::size_t last = key.rfind('.');
		if (first == std::string::npos || last == first)
		{
			continue; // item_service already warns about a malformed key; do not warn twice
		}
		if (std::string_view(key.c_str(), first) != loc::ns_spell)
		{
			continue;
		}
		const std::string entity = key.substr(first + 1, last - first - 1);
		const std::string_view field(key.c_str() + last + 1, key.size() - last - 1);
		const auto id = m_by_name.find(entity);
		if (id == m_by_name.end())
		{
			log::warning("localization: no spell definition for '{}' (skipped)", key);
			continue;
		}
		spell_definition& spell = m_spells.at(id->second);
		std::string locale = cell_text(record, "locale");
		std::string text = cell_text(record, "text");
		if (field == loc::field_name)
		{
			spell.names.emplace(std::move(locale), std::move(text));
			++strings;
		}
		else if (field == loc::field_description)
		{
			spell.descriptions.emplace(std::move(locale), std::move(text));
			++strings;
		}
	}

	log::info("spells: loaded {} spell(s), {} status(es), {} localized string(s){}", m_spells.size(),
	          m_statuses.size(), strings,
	          dropped_outcomes != 0 ? " - SOME OUTCOME ROWS WERE DROPPED (see the warnings above)" : "");
	return true;
}

// THE CLOSURE - declared in spell_service.h, which carries the full note on what it is and why it is a
// pure static. Kept small on purpose: everything that could go wrong with the forest is reported by the
// loader, and this function's only job is to be correct and to terminate.
hb::shared::game::aspect_set spell_service::aspect_closure(
	const std::unordered_map<int, aspect_node>& forest, const std::vector<int>& declared)
{
	namespace game = hb::shared::game;

	// `magic` FIRST AND UNCONDITIONALLY - world.db 0111 keeps it out of `spell_aspects` because every row
	// in `spells` is cast, so seeding it would state a constant sixty-four times. An empty declared set
	// therefore returns exactly cast_aspect_floor(), which is the unmigrated answer and a correct one.
	game::aspect_set carried = game::cast_aspect_floor();
	for (const int start : declared)
	{
		int current = start;
		// BOUNDED, AND THAT IS THE WHOLE POINT OF THE LOOP SHAPE. `add` already de-duplicates, so a cycle
		// adds nothing new after its first lap and the bound is what ends it; a chain deeper than the
		// bound loses only the ancestors past it, which the loader has already warned about by name.
		for (int depth = 0; depth < max_aspect_parent_depth; ++depth)
		{
			if (current <= static_cast<int>(game::damage_type::none))
			{
				break; // a root's parent, or a NULL that read as 0
			}
			carried.add(static_cast<game::damage_type>(current));
			const auto node = forest.find(current);
			if (node == forest.end())
			{
				break; // dangling: the ancestors that ARE reachable are still the truth about the pass
			}
			current = node->second.parent_id;
		}
	}
	return carried;
}

const spell_definition* spell_service::definition_of(int spell_id) const
{
	const auto found = m_spells.find(spell_id);
	return found != m_spells.end() ? &found->second : nullptr;
}

const spell_definition* spell_service::definition_of_name(std::string_view spell_name) const
{
	const auto found = m_by_name.find(std::string(spell_name));
	return found != m_by_name.end() ? definition_of(found->second) : nullptr;
}

const status_effect_definition* spell_service::status_of(int status_effect_id) const
{
	const auto found = m_statuses.find(status_effect_id);
	return found != m_statuses.end() ? &found->second : nullptr;
}

const status_effect_definition* spell_service::status_of_name(std::string_view internal_name) const
{
	for (const auto& [id, status] : m_statuses)
	{
		if (status.internal_name == internal_name)
		{
			return &status;
		}
	}
	return nullptr;
}

const std::vector<spell_outcome_def>* spell_service::outcome_set(int set_id) const
{
	const auto found = m_outcome_sets.find(set_id);
	return found != m_outcome_sets.end() ? &found->second : nullptr;
}

#ifdef DEF_CLAUDE_TESTING
bool spell_service::self_test_outcome_validator()
{
	namespace game = hb::shared::game;

	hb::shared::util::self_test_checks check;
	const auto sound = [](const spell_outcome_def& outcome) { return outcome_fault(outcome).empty(); };

	// --- THE CONDITIONAL RULE, WHICH IS WHY THIS TEST EXISTS (spells.md 4.50 item 4) ---
	//
	// A COSMETIC `none` ROW MUST SURVIVE. Celebrating Light is "no damage just visual and sound", and the
	// only way the engine can say that is an outcome that draws and applies nothing - because beats are
	// emitted PER OUTCOME, so an empty outcome set resolves with zero beats, and the client's sprite AND
	// its sound both live inside the beat loop. Until this rule was conditional the validator dropped the
	// row and the spell was unshippable in a way that looked, from the table, like a correctly seeded one.
	spell_outcome_def firework;
	firework.kind = static_cast<int>(game::outcome_kind::none);
	firework.beat_mode = beat_mode_single_at_aim;
	check(sound(firework), "validator: a `none` outcome that draws one beat at the aim is legal");
	firework.beat_mode = beat_mode_per_tile;
	check(sound(firework), "validator: a `none` outcome that draws per tile is legal");

	// AND A `none` ROW THAT DRAWS NOTHING IS STILL DROPPED. It applies nothing and shows nothing, which is
	// the exact silent-nothing this validator exists to turn into a boot warning - the relaxation is for
	// the picture, not for the kind.
	spell_outcome_def inert;
	inert.kind = static_cast<int>(game::outcome_kind::none);
	inert.beat_mode = beat_mode_none;
	check(!sound(inert), "validator: a `none` outcome that draws nothing either is still dropped");
	check(!cosmetic_outcome_draws(beat_mode_none) && cosmetic_outcome_draws(beat_mode_per_tile) &&
	          cosmetic_outcome_draws(beat_mode_single_at_aim) &&
	          cosmetic_outcome_draws(beat_mode_direct_only),
	      "validator: `none` is legal exactly when its beat mode draws");
	// `direct_only` DRAWS, so it must not fall into the inert branch. It is the one mode whose name reads
	// like a restriction, and `cosmetic_outcome_draws` is written as "not none" rather than as a list - so
	// this pins the answer for the fourth value instead of leaving it to that spelling's good luck. A
	// cosmetic outcome authored on it draws its impact tiles, which for every single-tile and area target
	// is at least the centre.
	firework.beat_mode = beat_mode_direct_only;
	check(sound(firework), "validator: a `none` outcome that draws its direct tiles only is legal");

	// --- THE REST OF THE TABLE, so a future edit to the `none` case cannot quietly loosen a neighbour ---
	//
	// Each of these is a row that would look authored and working from the table while doing NOTHING at
	// cast time, which is the single failure mode this validator exists for. They are pinned in both
	// directions: the faulted shape is refused AND the sound shape is accepted, because a validator that
	// rejected everything would pass a one-sided test while emptying the catalogue.
	spell_outcome_def damage;
	damage.kind = static_cast<int>(game::outcome_kind::damage);
	check(!sound(damage), "validator: a damage outcome with no magnitude is dropped");
	damage.magnitude_max = 10;
	check(sound(damage), "validator: a damage outcome with a magnitude is accepted");

	spell_outcome_def status;
	status.kind = static_cast<int>(game::outcome_kind::apply_status);
	check(!sound(status), "validator: apply_status without a status_effect_id is dropped");
	status.status_effect_id = 1;
	// ZERO IS THE INDEFINITE SHAPE, AND IT MUST BE ACCEPTED (user, 2026-09-08). This assertion is the
	// inverse of the one that stood here until Invisibility became indefinite: the row it pins is exactly
	// the row the old validator rejected, so a re-tightening to `<= 0` would compile, pass everything else,
	// and delete the spell at boot with a warning that says the author forgot a duration.
	check(sound(status), "validator: apply_status with duration_ms 0 is accepted - 0 means INDEFINITE");
	status.duration_ms = -1;
	check(!sound(status), "validator: apply_status with a NEGATIVE duration is dropped");
	status.duration_ms = 30000;
	check(sound(status), "validator: apply_status with a status and a duration is accepted");

	spell_outcome_def restore;
	restore.kind = static_cast<int>(game::outcome_kind::restore_pool);
	restore.magnitude_max = 10;
	check(!sound(restore), "validator: restore_pool with the pool still 0 is dropped");
	restore.pool = static_cast<int>(game::stat_pool::mp);
	check(sound(restore), "validator: restore_pool naming a pool is accepted");

	// --- AND THE ASYMMETRY BETWEEN THE TWO POOL KINDS (spells.md 4.50 item 5) ---
	//
	// Stamina Drain is *"literally opposite of Stamina Recovery"*, which makes the two kinds mirror images
	// in every respect BUT ONE: hp. A restore into hp is a deliberate redundancy against outcome_kind::heal
	// and ends in the same apply_health_delta call, so it costs nothing to allow. A drain OUT of hp is
	// damage, and damage has a path this kind does not have - mitigation, the graze, the criminal brand,
	// experience, the kill - so a row spelling damage this way would take hp off a player while killing
	// nobody and branding nobody.
	//
	// PINNED IN ALL FOUR DIRECTIONS, because the failure is silent from the table either way: the drain-hp
	// row must be refused, the restore-hp row must NOT be (a symmetric over-tightening would delete a legal
	// authoring), and both kinds must still accept sp.
	spell_outcome_def drain;
	drain.kind = static_cast<int>(game::outcome_kind::drain_pool);
	drain.magnitude_max = 10;
	drain.pool = static_cast<int>(game::stat_pool::sp);
	check(sound(drain), "validator: drain_pool on sp is accepted (Stamina Drain's own shape)");
	drain.pool = static_cast<int>(game::stat_pool::hp);
	check(!sound(drain), "validator: drain_pool on hp is dropped - draining hp is damage");
	restore.pool = static_cast<int>(game::stat_pool::hp);
	check(sound(restore), "validator: restore_pool on hp is still accepted (the 4.38 redundancy)");
	drain.pool = static_cast<int>(game::stat_pool::mp);
	drain.magnitude_max = 0;
	check(!sound(drain), "validator: drain_pool with no magnitude is dropped");

	// AN ITEM-ONLY KIND AND AN OUT-OF-RANGE ONE. The schema deliberately carries no upper-bound CHECK on
	// `kind`, so `default:` is the ONLY thing standing between a typo and a cast that resolves nothing.
	spell_outcome_def feeding;
	feeding.kind = static_cast<int>(game::outcome_kind::satiate_hunger);
	check(!sound(feeding), "validator: satiate_hunger is an item outcome and is dropped on a spell");
	spell_outcome_def bogus;
	bogus.kind = 9999;
	check(!sound(bogus), "validator: an out-of-range kind is dropped");

	// THE THREE KINDS WHOSE ROW PARAMETERIZES NOTHING. Recall's destination is derived from the SUBJECT'S
	// faction, a resurrection's hp share is a server rule, and a scan returns whatever the target has - so
	// none of the three has a column that can be left empty and none can be shape-faulted. Pinned so a
	// later edit cannot invent a requirement for them and silently drop three working spells; the day one
	// of them gains an authored destination or amount, THIS is the assertion that has to change with it.
	spell_outcome_def bare;
	bare.kind = static_cast<int>(game::outcome_kind::teleport);
	check(sound(bare), "validator: a teleport row needs no columns (Recall derives its destination)");
	bare.kind = static_cast<int>(game::outcome_kind::resurrect);
	check(sound(bare), "validator: a resurrect row needs no columns");
	bare.kind = static_cast<int>(game::outcome_kind::scan_vitals);
	check(sound(bare), "validator: a scan_vitals row needs no columns");

	// SUMMON STILL NEEDS ITS CREATURE, and it is the counterweight to the three above: a summon row with no
	// creature_id is the silent nothing this validator is for - the spell casts, draws and conjures
	// nobody - and it is exactly the row a weighted candidate list makes easy to leave half-authored.
	spell_outcome_def conjure;
	conjure.kind = static_cast<int>(game::outcome_kind::summon);
	check(!sound(conjure), "validator: summon without a creature_id is dropped");
	conjure.creature_id = 7;
	check(sound(conjure), "validator: summon naming a creature is accepted");

	return check.ok();
}

bool spell_service::self_test_aspect_closure()
{
	namespace game = hb::shared::game;

	hb::shared::util::self_test_checks check;

	const auto code = [](game::damage_type aspect) { return static_cast<int>(aspect); };

	// THE SEEDED FOREST, restated as a fixture rather than read from a database, because the three
	// properties below have to hold for ANY forest and the shipped rows are asserted separately by
	// self_test_seeded_aspect_sets. Nothing here claims to be the seed.
	const std::unordered_map<int, aspect_node> forest = {
		{code(game::damage_type::earth), {"earth", 0}},
		{code(game::damage_type::air), {"air", 0}},
		{code(game::damage_type::fire), {"fire", 0}},
		{code(game::damage_type::water), {"water", 0}},
		{code(game::damage_type::physical), {"physical", 0}},
		{code(game::damage_type::magic), {"magic", 0}},
		{code(game::damage_type::poison), {"poison", code(game::damage_type::earth)}},
		{code(game::damage_type::electric), {"electric", code(game::damage_type::air)}},
		{code(game::damage_type::energy), {"energy", code(game::damage_type::magic)}},
		{code(game::damage_type::burn), {"burn", code(game::damage_type::fire)}},
		{code(game::damage_type::ice), {"ice", code(game::damage_type::water)}},
	};

	// --- THE CLOSURE ITSELF, AND `electric` IS THE CASE 4.63 IS WRITTEN AROUND ---
	//
	// A walk that stopped at the declared aspect would still let Magic Protection work, because `magic` is
	// added unconditionally, so the only symptom would be a Lightning Protection row that fails to reduce
	// Lightning Bolt - a row nobody has written yet. It is not decidable from a running game.
	const game::aspect_set lightning = aspect_closure(forest, {code(game::damage_type::electric)});
	check(lightning.contains(game::damage_type::electric) &&
	          lightning.contains(game::damage_type::air) && lightning.contains(game::damage_type::magic),
	      "aspect closure: a declared `electric` carries {magic, air, electric}");
	check(lightning.size() == 3, "aspect closure: `electric` carries those three and nothing else");

	// AND THE HALF THAT PROVES THE FOREST IS DOING WORK: Magic Missile declares `energy` and must carry NO
	// `air` at all. Before 0111 it was element 2 (air) and indistinguishable from Lightning Bolt, which is
	// the exact ambiguity that made "all electric spells" unanswerable.
	const game::aspect_set missile = aspect_closure(forest, {code(game::damage_type::energy)});
	check(missile.contains(game::damage_type::energy) && missile.contains(game::damage_type::magic),
	      "aspect closure: a declared `energy` carries {magic, energy}");
	check(!missile.contains(game::damage_type::air),
	      "aspect closure: an energy spell carries no `air` - the re-classification 4.63 is named for");

	// A ROOT DECLARES ITSELF AND STOPS. `fire` has no parent, so a bare fire spell is {magic, fire} and
	// must not pick up `burn` - a parent catches its children, never the other way round.
	const game::aspect_set fire = aspect_closure(forest, {code(game::damage_type::fire)});
	check(fire.contains(game::damage_type::fire) && fire.contains(game::damage_type::magic),
	      "aspect closure: a declared root carries itself and `magic`");
	check(!fire.contains(game::damage_type::burn),
	      "aspect closure: a parent does not inherit its children - `fire` is not `burn`");

	// TWO DECLARED FLAVOURS, which no row seeds today and the table is shaped to allow (PRIMARY KEY on the
	// pair, no uniqueness on spell_id). Pinned because the day it is seeded it must already work.
	const game::aspect_set both =
		aspect_closure(forest, {code(game::damage_type::electric), code(game::damage_type::burn)});
	check(both.contains(game::damage_type::air) && both.contains(game::damage_type::fire) &&
	          both.contains(game::damage_type::electric) && both.contains(game::damage_type::burn),
	      "aspect closure: two declared aspects each contribute their own ancestors");
	check(both.size() == 5, "aspect closure: two flavours compose without duplicating `magic`");

	// --- ABSENT TABLES DEGRADE TO {magic}, WHICH IS TODAY'S BEHAVIOUR AND MUST STAY EXACT ---
	const std::unordered_map<int, aspect_node> no_forest;
	check(aspect_closure(no_forest, {}).size() == 1 &&
	          aspect_closure(no_forest, {}).contains(game::damage_type::magic),
	      "aspect closure: no forest and no declaration is exactly {magic}");
	check(aspect_closure(forest, {}).size() == 1,
	      "aspect closure: a spell with no spell_aspects row is exactly {magic}");
	// AND A DECLARATION WITH NO FOREST still carries what it declared. This is the half-migrated shape -
	// `spell_aspects` present, `aspects` empty - and losing the declared aspect here would be worse than
	// losing its ancestors, because it is the one thing the row actually says.
	const game::aspect_set orphan = aspect_closure(no_forest, {code(game::damage_type::electric)});
	check(orphan.contains(game::damage_type::electric) && orphan.contains(game::damage_type::magic) &&
	          orphan.size() == 2,
	      "aspect closure: a declared aspect with no forest still carries itself and `magic`");

	// --- A HOSTILE PARENT CHAIN TERMINATES, and nothing but this can tell whether it does ---
	//
	// SQLite refuses self-parenting with a CHECK and cannot express "no cycles" in one, so no seeded row
	// can produce either of the two below. A walk without a bound would hang the BOOT, which is the one
	// failure mode a self-test has to reach before a database does.
	constexpr int hostile_a = 20;
	constexpr int hostile_b = 21;
	constexpr int hostile_self = 22;
	const std::unordered_map<int, aspect_node> cycle = {
		{hostile_a, {"a", hostile_b}},
		{hostile_b, {"b", hostile_a}},
		{hostile_self, {"self", hostile_self}},
	};
	const game::aspect_set looped = aspect_closure(cycle, {hostile_a});
	check(looped.size() == 3, "aspect closure: a two-node cycle terminates and carries {magic, a, b}");
	check(looped.contains(game::damage_type::magic),
	      "aspect closure: a cycle does not cost the pass its `magic`");
	const game::aspect_set self_parent = aspect_closure(cycle, {hostile_self});
	check(self_parent.size() == 2, "aspect closure: a self-parent terminates and adds itself once");

	// A CHAIN LONGER THAN THE BOUND, which is the honest cost of bounding it: the ancestors past the bound
	// are not carried, and the loader has already warned by name. Asserted so the loss is a KNOWN one -
	// the alternative is a walk that cannot be trusted to return.
	std::unordered_map<int, aspect_node> deep;
	constexpr int chain_base = 30;
	constexpr int chain_length = max_aspect_parent_depth + 4; // longer than the bound, on purpose
	for (int step = 0; step < chain_length; ++step)
	{
		// each links to the next; the last names a parent that does not exist, so only the bound ends it
		deep.emplace(chain_base + step, aspect_node{"deep", chain_base + step + 1});
	}
	const game::aspect_set walked = aspect_closure(deep, {chain_base});
	check(walked.size() <= game::max_pass_aspects,
	      "aspect closure: a chain deeper than the bound cannot overflow the pass set");
	check(walked.size() == static_cast<std::size_t>(max_aspect_parent_depth) + 1,
	      "aspect closure: the walk stops at exactly max_aspect_parent_depth ancestors");

	// --- THE SET'S OWN SEMANTICS, which the closure relies on and nothing else pins ---
	game::aspect_set set;
	check(set.size() == 0 && !set.contains(game::damage_type::magic),
	      "aspect set: a fresh set is empty and carries nothing");
	check(set.add(game::damage_type::fire) && set.size() == 1, "aspect set: add stores an aspect");
	check(set.add(game::damage_type::fire) && set.size() == 1,
	      "aspect set: adding the same aspect twice is a no-op, not an error");
	check(!set.add(game::damage_type::none) && set.size() == 1,
	      "aspect set: `none` is never carried");
	for (std::size_t filled = set.size(); filled < game::max_pass_aspects; ++filled)
	{
		// codes 40+ name nothing; the set stores a code, it does not validate one
		set.add(static_cast<game::damage_type>(40 + filled));
	}
	check(set.full() && set.size() == game::max_pass_aspects, "aspect set: it fills at its capacity");
	check(!set.add(game::damage_type::ice), "aspect set: a full set REFUSES rather than overwriting");
	check(set.add(game::damage_type::fire),
	      "aspect set: a full set still reports an aspect it already carries");

	return check.ok();
}

bool spell_service::self_test_seeded_aspect_sets(const spell_service& spells)
{
	namespace game = hb::shared::game;

	hb::shared::util::self_test_checks check;

	// A DATABASE WITHOUT THE FOREST IS BEHIND, NOT BROKEN - the same rule, and the same reason, as the
	// Berserk half of self_test_damage_output_composition. The seed is the sql side's deliverable; failing
	// here would make a code self-test report a deployment step. The skip is LOGGED so a run that proves
	// nothing says so, rather than passing quietly.
	if (spells.aspect_count() == 0)
	{
		log::info("self-test skip: world.db has no aspect forest (needs schema 111) - the closure rules are "
		          "covered by self_test_aspect_closure, but nothing here read a seeded row");
		return check.ok();
	}

	// THE THREE SETS 4.63 NAMES AS THE PROOF THE DESIGN IS RIGHT, read from the catalog rather than
	// restated. Each names a SPELL and asks what it carries - stable in a way that naming a code is not,
	// since world.db 0060 reseeded `spells` onto auto-increment and nothing may hardcode an id.
	const auto carries = [&check, &spells](std::string_view spell_name, game::damage_type aspect,
	                                       bool expected, const char* what)
	{
		const spell_definition* spell = spells.definition_of_name(spell_name);
		if (spell == nullptr)
		{
			// a spell the catalogue does not hold is a seeding question, not a closure fault
			log::info("self-test skip: no spell '{}' in the catalog", spell_name);
			return;
		}
		check(spell->aspects.contains(aspect) == expected, what);
	};

	carries("lightning_bolt", game::damage_type::electric, true,
	        "seeded aspects: lightning_bolt declares `electric`");
	carries("lightning_bolt", game::damage_type::air, true,
	        "seeded aspects: lightning_bolt inherits `air` from the forest, not from a stored row");
	carries("lightning_bolt", game::damage_type::magic, true,
	        "seeded aspects: lightning_bolt carries `magic` because it was cast");

	// THE RE-CLASSIFICATION, AND IT IS THE ONE THAT COULD REGRESS SILENTLY. Magic Missile still reads
	// `element` 2 (air) in the spells table - world.db 0111 section 6 leaves the column alone on purpose,
	// because zeroing it is a CLIENT regression - so `element` and the aspect set DISAGREE here by design,
	// and the aspect set is authoritative. A future tidy-up that derived the set from `element` would
	// compile, pass everything else, and put `air` back on five energy spells.
	carries("magic_missile", game::damage_type::energy, true,
	        "seeded aspects: magic_missile declares `energy`");
	carries("magic_missile", game::damage_type::air, false,
	        "seeded aspects: magic_missile carries NO `air`, though spells.element still says 2");
	carries("bloody_shock_wave", game::damage_type::blood, true,
	        "seeded aspects: bloody_shock_wave declares `blood`");
	carries("bloody_shock_wave", game::damage_type::air, false,
	        "seeded aspects: bloody_shock_wave carries no `air` either");

	// THE THREE CODES THIS PHASE APPENDED TO damage.h, asked of the forest by NAME - which is the one
	// check that catches the enum and the migration disagreeing. If 0111 ever moved `burn` off 14, this
	// says so instead of the game quietly reading a database through the wrong names.
	carries("meteor_strike", game::damage_type::burn, true,
	        "seeded aspects: meteor_strike declares `burn` (damage.h 14 == aspects.id 14)");
	carries("meteor_strike", game::damage_type::fire, true,
	        "seeded aspects: meteor_strike inherits `fire`");
	carries("ice_storm", game::damage_type::ice, true,
	        "seeded aspects: ice_storm declares `ice` (damage.h 15 == aspects.id 15)");
	carries("ice_storm", game::damage_type::water, true, "seeded aspects: ice_storm inherits `water`");

	// AND A NEUTRAL SPELL, one of the twenty-five that read as blank before 0111. It is the largest group
	// and the reason `energy` exists at all: they were never elementless, there was simply no value that
	// said so.
	carries("heal", game::damage_type::magic, true, "seeded aspects: even a heal carries `magic`");
	carries("berserk", game::damage_type::energy, true,
	        "seeded aspects: a ward that read as blank now carries the neutral `energy`");
	// BERSERK IS A ROW ON `physical` AND MUST STILL NOT REACH A SPELL. The caster's output scale now asks
	// the spell's SET rather than a bare `magic`, so this is the assertion that the widening did not
	// quietly hand every mage a berserker's damage.
	carries("berserk", game::damage_type::physical, false,
	        "seeded aspects: no spell carries `physical`, so Berserk cannot reach a cast");
	carries("magic_missile", game::damage_type::physical, false,
	        "seeded aspects: a damaging spell carries no `physical` either");
	// AND `arrow`, WHICH IS THE OTHER LIVE ROW AND THE EASIER ONE TO MISS. arrow_protection authors a real
	// 50% on `arrow` today and reaches nothing, because no pass in this server produces the aspect - so a
	// spell that ever picked it up would quietly lose half its damage to a ward authored for bows.
	// `arrow`'s parent is `physical`, so this and the two above are the same negative asked three ways.
	carries("lightning_bolt", game::damage_type::arrow, false,
	        "seeded aspects: no spell carries `arrow`, so Arrow Protection's live 50% cannot reach a cast");

	return check.ok();
}
#endif

} // namespace hb::server
