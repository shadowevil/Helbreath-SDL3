#include "spell_service.h"

#include "shared/db/cell_readers.h"
#include "shared/game/localization.h"
#include "shared/game/spell.h"
#include "shared/net/protocol.h"
#include "shared/util/log.h"
#include "shared/util/self_test.h"

#include <algorithm>
#include <array>
#include <format>
#include <map>
#include <optional>
#include <string>
#include <unordered_set>
#include <utility>

namespace hb::server
{

	// Restates the wire's beat cap (spell_service.h is included by every service; the protocol header is not
	// cheap) so a count the wire cannot carry fails the build rather than silently truncating a volley.
	static_assert(max_strike_count == static_cast<int>(hb::shared::net::max_spell_beats),
	              "max_strike_count must equal hb::shared::net::max_spell_beats - each strike is one beat");
	// Corridor splash ceiling, restated for the same reason: a step's splash square is (2r+1)^2 tiles across
	// many steps, so a square alone exceeding the beat schedule is a footprint no cast could ever draw.
	static_assert((2 * max_line_splash_radius + 1) * (2 * max_line_splash_radius + 1) <=
	                  static_cast<int>(hb::shared::net::max_spell_beats),
	              "max_line_splash_radius must keep one step's splash square inside the beat schedule");
	static_assert((2 * (max_line_splash_radius + 1) + 1) * (2 * (max_line_splash_radius + 1) + 1) >
	                  static_cast<int>(hb::shared::net::max_spell_beats),
	              "max_line_splash_radius must be the LARGEST such radius, or the ceiling is arbitrary");

	using hb::shared::db::cell_int;
	using hb::shared::db::cell_real;
	using hb::shared::db::cell_text;

	namespace game = hb::shared::game;

	// Boot validator for one outcome row; see spell_service.h for why it is public static.
	std::string_view spell_service::outcome_fault(const spell_outcome_def& outcome)
	{
		namespace game = hb::shared::game;

		switch (static_cast<game::outcome_kind>(outcome.kind))
		{
		case game::outcome_kind::none:
			// Conditional on whether the row still draws (plans/spells.md 4.50 item 4, Celebrating Light) - see
			// spell_service.h's cosmetic_outcome_draws. Do not re-tighten to the old unconditional refusal.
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
			// 0 means indefinite (user, 2026-09-08, Invisibility; plans/spells.md 4.62/2800-2820); only a
			// negative duration is refused as nonsense. This validator cannot check that something else (a
			// break column, a remove_status outcome, or logout) will end an indefinite status - it only refuses
			// the shape, never the meaning.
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
			// The pool selector is mandatory for these two - a row left at the column default would move
			// nothing at cast time while looking authored.
			switch (static_cast<game::stat_pool>(outcome.pool))
			{
			case game::stat_pool::none:
				return "restore_pool/drain_pool without a pool (spell_outcomes.pool is still 0)";
			case game::stat_pool::hp:
				// hp is restore-only (plans/spells.md 4.50 item 5): a restore is a deliberate redundancy
				// against outcome_kind::heal, but a drain IS damage and belongs on that path (mitigation,
				// the brand, experience, the kill) - refused here rather than repaired.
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
			// Nothing on the row to get wrong (Possession #26): it takes whatever is on top of the tile, and
			// its only column is the target. chance_pct is never read here either - a stray value costs nothing.
			return {};
		case game::outcome_kind::damage_durability:
			// Both numbers are mandatory - either missing wears nothing off (bug 0018's silent-nothing shape).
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
			// Half of the field gate (ground_fields.md 7/9; hard rule 9: invalid data is logged and disabled,
			// never silently accepted) - everything answerable from the row alone. The other half, that the
			// referenced payload set exists and uses a target a field can honour, runs as a second pass once
			// outcomes_by_set is built. All four checks are mandatory: each alone leaves a field that looks
			// authored but does nothing.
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
			// Nothing to check on the row - Recall (#12) derives its destination from the subject's faction
			// rather than authoring one (plans/spells.md 4.50 item 6).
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

	// Declared in spell_service.h, which carries the full note on why a field payload row cannot use every
	// cast-row shape (no caster/named target to anchor against, and create_item/place_field/... would run
	// every field tick rather than once per cast).
	std::string_view spell_service::field_payload_fault(const spell_outcome_def& outcome)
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
		// The four resolvers of spells.md 4.50, refused the day they were built rather than left silently inert.
		case game::outcome_kind::summon:
			return "a field payload row may not summon - a 5x5 field ticking 30 times would conjure 750 "
			       "creatures, and a placed field has no caster to charge them against";
		case game::outcome_kind::resurrect:
			return "a field payload row may not resurrect - it is a request from a CASTER, and a placed field "
			       "has none";
		case game::outcome_kind::scan_vitals:
			return "a field payload row may not scan_vitals - the answer goes to the CASTER alone and a placed "
			       "field has none";
		case game::outcome_kind::teleport:
			// Unlike the others this would actually work - refused until designed, not fallen into.
			return "a field payload row may not teleport - a hazard that recalls whoever enters it is a "
			       "mechanic nobody has designed, not a side effect to fall into";
		case game::outcome_kind::steal_ground_item:
			return "a field payload row may not steal_ground_item - the item goes into the CASTER's bag and a "
			       "placed field has none";
		case game::outcome_kind::damage_durability:
			return "a field payload row may not damage_durability - a per-tick 25% would destroy a full set of "
			       "equipment in the first second of the field";
		default:
			return {};
		}
	}

	bool spell_service::load(hb::shared::db::database& world)
	{
		m_spells.clear();
		m_by_name.clear();
		m_statuses.clear();
		m_outcome_sets.clear();

		// Status catalog first, so an outcome's status reference resolves. SELECT * rather than named columns:
		// naming a column a not-yet-migrated world.db lacks would fail the whole statement. That tolerance means
		// an absent column reads as a zero, so presence is checked explicitly below and named in a boot warning
		// (bug 0018's silent-nothing shape - "every shield grants +0 defence").
		bool status_columns_checked = false;
		for (const hb::shared::db::row& record : world.select("status_effects", {}, {}))
		{
			if (!status_columns_checked)
			{
				status_columns_checked = true;
				// `protection` is not in this list - it moved to status_effect_damage_modifiers, checked where
				// that table is read. `disguises_factions` / `masks_identity` are, even though only the client
				// acts on them (through the status cache row), because this is the only check that would catch
				// a world.db missing that migration. `cast_success_modifier_pct` is deliberately absent: world.db
				// 0106 removed its last consumer, so warning about it would train the eye to skip real warnings.
				for (const std::string_view column :
				     {"defense_bonus", "display_id", "speed_modifier_factor", "breaks_on_damage",
				      "jumbles_chat", "hides_from_enemies", "inverts_movement", "disguises_factions",
				      "masks_identity", "breaks_on_cast", "breaks_on_attack"})
				{
					if (record.find(std::string(column)) == record.end())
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
				// --- persists_through_death: AN ERROR, NOT A WARNING (world.db 0116; spells.md 4.79) ---
				//
				// An error, not a warning (world.db 0116; plans/spells.md 4.79): absence degrades to the ruling
				// itself - death clears every status - so nothing breaks, but a server newer than its data still
				// should not run.
				if (record.find("persists_through_death") == record.end())
				{
					int schema = 0;
					for (const hb::shared::db::applied_migration& step : world.migration_history())
					{
						schema = std::max(schema, step.version);
					}
					log::error("spells: world.db is at schema {} and status_effects has no 'persists_through_death' "
					           "column - this server needs world.db {} (.claude/design/plans/spells.md 4.79). Running "
					           "DEGRADED: every status is treated as not persisting, so a death clears every status - "
					           "the ruling's own default, and what every row seeded before {} says anyway",
					           schema, persists_through_death_world_schema, persists_through_death_world_schema);
				}
			}
			status_effect_definition status;
			status.id = static_cast<int>(cell_int(record, "id"));
			status.internal_name = cell_text(record, "internal_name");
			status.positive = cell_int(record, "positive") != 0;
			status.exclusive_group = static_cast<int>(cell_int(record, "exclusive_group"));
			// Checked against the enum, not copied through (hard rule 9; plans/spells.md 4.81/3913) - a u8 cast
			// used to wrap an unknown code onto a named policy. An unnamed policy now disables the whole status.
			const std::int64_t authored_reapply_policy = cell_int(record, "reapply_policy");
			if (!game::is_known_reapply_policy(authored_reapply_policy))
			{
				log::error("spells: status '{}' (id {}) authors reapply_policy {}, which names no policy (0 refuse, "
				           "1 refresh, 2 overwrite, 3 stack, 4 strongest) - the status is DISABLED, and every outcome "
				           "naming it is dropped",
				           status.internal_name, status.id, authored_reapply_policy);
				continue;
			}
			status.reapply_policy = static_cast<int>(authored_reapply_policy);
			status.max_stacks = std::max(1, static_cast<int>(cell_int(record, "max_stacks")));
			status.default_tick_ms = static_cast<int>(cell_int(record, "default_tick_ms"));
			status.blocks_move = cell_int(record, "blocks_move") != 0;
			status.blocks_attack = cell_int(record, "blocks_attack") != 0;
			status.blocks_cast = cell_int(record, "blocks_cast") != 0;
			status.blocks_pickup = cell_int(record, "blocks_pickup") != 0;
			// world.db 0096, read on the damage path rather than any action gate. Absent = 0 = unbreakable, the
			// safe direction - a pre-0096 hold keeps running to its stated expiry.
			status.breaks_on_damage = cell_int(record, "breaks_on_damage") != 0;
			// world.db 0104, read at the two action sites rather than in status_gates. Absent = 0 = "acting ends
			// nothing", the pre-migration behaviour.
			status.breaks_on_cast = cell_int(record, "breaks_on_cast") != 0;
			status.breaks_on_attack = cell_int(record, "breaks_on_attack") != 0;
			// world.db 0116 (plans/spells.md 4.79). Absent = 0 = does not persist, the ruling itself; the
			// first-row check above already logged that as an error.
			status.persists_through_death = cell_int(record, "persists_through_death") != 0;
			// world.db 0101, the system-spell columns (plans/spells.md 4.50 items 20/22/27). Every default is
			// the pre-migration behaviour, and cell_int on an absent column already yields that neutral 0.
			// `cast_success_modifier_pct` was the fourth and is deliberately not read. world.db 0106 left it
			// with no author (see status_effect_definition for the whole argument); the column stays in the
			// schema as a future capability and every consumer of it was removed with 0106.
			status.jumbles_chat = cell_int(record, "jumbles_chat") != 0;
			status.hides_from_enemies = cell_int(record, "hides_from_enemies") != 0;
			status.inverts_movement = cell_int(record, "inverts_movement") != 0;
			// A factor's safe value is 1.0, but an absent column reads as 0.0 (infinite action time for speed,
			// "deals nothing" for damage) - so presence is tested and a missing column repairs to normal rather
			// than being trusted (see hb::shared::game::speed_modifier_factor_normal).
			const auto factor_or_normal = [&record](std::string_view column, double normal) -> double
			{
				return record.find(std::string(column)) != record.end() ? cell_real(record, column) : normal;
			};
			const double authored_speed =
				factor_or_normal("speed_modifier_factor", game::speed_modifier_factor_normal);
			status.speed_modifier_factor = std::max(authored_speed, game::speed_modifier_factor_floor);
			if (authored_speed < game::speed_modifier_factor_floor)
			{
				// A pre-CHECK database can hold a 0 or negative factor, which divides by zero in status_gates.
				log::warning("spells: status '{}' (id {}) authors speed_modifier_factor {} - clamped to {}. A "
				             "factor at or below zero is an infinite action time, not immobility; use "
				             "blocks_move / blocks_attack for that (.claude/design/plans/spells.md 4.39)",
				             status.internal_name, status.id, authored_speed, status.speed_modifier_factor);
			}
			// NEITHER PROTECTION NOR THE DAMAGE FACTOR IS READ HERE, and that is not an omission: both moved off
			// this table into status_effect_damage_modifiers, which is read once after this loop closes.
			status.damage_floor_hp = static_cast<int>(cell_int(record, "damage_floor_hp"));
			status.defense_bonus = static_cast<int>(cell_int(record, "defense_bonus"));
			// NULL is "no aura" since the standards wave (it was ''), and cell_text reads NULL as "" - so memory keeps
			// its one spelling of "none" while the column keeps its own. The boot reference sweep reports a stored ''.
			status.display_id = cell_text(record, "display_id");
			m_statuses.emplace(status.id, std::move(status));
		}

		// Per-aspect damage modifiers (world.db 0078's status_effect_damage_modifiers), a child table so a new
		// element costs an enum value and a seed row rather than a column (shared/game/damage.h). Read after
		// the statuses since each row attaches to one. Tolerant of the table not existing: a pre-0078 world.db
		// then yields no rows and every status keeps "no protection", never "everything is immune".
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
			// Kept and named rather than dropped (world.db 0112; plans/spells.md 4.73b): no hit carries a
			// retired type any more, so the row is inert, but 0112 refuses to migrate while one exists - this
			// can only fire on a database hand-edited afterwards.
			if (game::is_retired_damage_type(modifier.aspect))
			{
				log::warning("spells: status '{}' (id {}) authors a damage modifier on retired damage type {} - no hit "
				             "carries a retired type since world.db 0112, so this row reduces and scales nothing "
				             "(.claude/design/plans/spells.md 4.73b)",
				             owner->second.internal_name, owner->second.id, aspect);
			}
			// Clamped and said out loud (bug 0018's silent-clamp shape) - above 100 would flip the scale's sign
			// and heal what it was hit by.
			const int authored_protection = static_cast<int>(cell_int(record, "protection_pct"));
			modifier.protection_pct = std::clamp(authored_protection, game::magic_protection_pct_none,
			                                     game::magic_protection_pct_immune);
			if (authored_protection != modifier.protection_pct)
			{
				log::warning("spells: status '{}' (id {}) authors protection_pct {} on damage type {} - clamped "
				             "to {}. Only PROTECTION is implemented ({}..{}); above {} would amplify the hit "
				             "instead of blunting it (.claude/design/plans/spells.md 4.39)",
				             owner->second.internal_name, owner->second.id, authored_protection, aspect,
				             modifier.protection_pct, game::magic_protection_pct_none,
				             game::magic_protection_pct_immune, game::magic_protection_pct_immune);
			}
			// Read by world_runtime's status_damage_output_scale; 0 is legal ("deals nothing"), only negative
			// is an authoring error.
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
			// Presence, not value (SELECT * - an unmigrated column is simply absent and cell_int reads 0), each
			// checked and named separately below since a missing column's symptom differs and would otherwise
			// be diagnosed as one fault. Checked on the first row only.
			if (!outcome_columns_checked)
			{
				outcome_columns_checked = true;
				if (record.find("emits_beats") == record.end())
				{
					log::warning("spells: world.db spell_outcomes has no 'emits_beats' column - every outcome "
					             "draws one beat PER TILE (the visible default), so a splash authored to be "
					             "unseen still draws and an area spell authored to draw once still draws once "
					             "per tile, until world.db migration 0063 is applied "
					             "(.claude/design/plans/spells.md 4.42)");
				}
				if (record.find("strike_count") == record.end() ||
				    record.find("scatter_radius") == record.end())
				{
					log::warning("spells: world.db spell_outcomes has no 'strike_count' / 'scatter_radius' "
					             "columns - every outcome resolves as ONE strike at its aim with no scatter "
					             "(exactly the pre-multi-strike behaviour), so a spell authored as a volley "
					             "lands as a single point until world.db migration 0072 is applied "
					             "(.claude/design/plans/spells.md 4.48)");
				}
				if (record.find("strike_step_ms") == record.end())
				{
					log::warning("spells: world.db spell_outcomes has no 'strike_step_ms' column - every "
					             "volley keeps the DERIVED stagger, so its strikes are spread only by their "
					             "own distance from the caster and a tight scatter lands them within one "
					             "beat of each other, until world.db migration 0073 is applied "
					             "(.claude/design/plans/spells.md 4.48)");
				}
				if (record.find("splash_damage_pct") == record.end())
				{
					log::warning("spells: world.db spell_outcomes has no 'splash_damage_pct' column - every "
					             "tile of a damage outcome pays the FULL roll, with no direct-versus-splash "
					             "falloff at all (exactly the pre-splash behaviour), until world.db migration "
					             "0084 is applied");
				}
				if (record.find("field_shape") == record.end())
				{
					log::warning("spells: world.db spell_outcomes has no 'field_shape' / 'field_width' / "
					             "'field_height' / 'field_group' / 'field_outcome_set_id' columns - NO SPELL "
					             "CAN PLACE A PERSISTENT GROUND FIELD, and every place_field row is dropped as "
					             "shapeless, until world.db migration 0093 is applied "
					             "(.claude/design/plans/ground_fields.md)");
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
			// Absent reads as drawn per tile, the noisy side of the fault (migration 0063/0069; plans/spells.md
			// 4.42). An unknown value is repaired to per_tile rather than trusted, since the mode set is closed
			// and falling through would make the outcome invisible - the one failure 4.42 exists to avoid.
			const bool has_beat_mode = record.find("emits_beats") != record.end();
			const int authored_beat_mode =
				has_beat_mode ? static_cast<int>(cell_int(record, "emits_beats")) : beat_mode_per_tile;
			outcome.beat_mode = is_known_beat_mode(authored_beat_mode) ? authored_beat_mode : beat_mode_per_tile;
			if (outcome.beat_mode != authored_beat_mode)
			{
				log::warning("spells: outcome {} authors emits_beats {} which is not a known beat mode "
				             "({} = none, {} = per tile, {} = one beat at the aim, {} = direct tiles only) - "
				             "drawn per tile (.claude/design/plans/spells.md 4.42)",
				             outcome.id, authored_beat_mode, beat_mode_none, beat_mode_per_tile,
				             beat_mode_single_at_aim, beat_mode_direct_only);
			}

			// Multi-strike (migration 0072; plans/spells.md 4.48). Absent scatter_radius reads as the fallback
			// zero directly; strike_count floors at 1 either way, since 0 strikes is not a resolver behaviour.
			// The ceiling is said out loud: the schema's CHECK is a lower bound only, so an authored 10000 is
			// legal SQL but would schedule far more than the wire's max_strike_count can draw.
			const bool has_strike_count = record.find("strike_count") != record.end();
			const int authored_strike_count =
				has_strike_count ? static_cast<int>(cell_int(record, "strike_count")) : strike_count_single;
			outcome.strike_count = std::clamp(authored_strike_count, strike_count_single, max_strike_count);
			if (authored_strike_count != outcome.strike_count)
			{
				log::warning("spells: outcome {} authors strike_count {} - clamped to {}. Each strike is one "
				             "beat and one spell_cast_resolved carries at most {} of them, so a larger count "
				             "cannot be drawn however it resolves (.claude/design/plans/spells.md 4.48)",
				             outcome.id, authored_strike_count, outcome.strike_count, max_strike_count);
			}
			// No upper clamp, deliberately: unlike strike_count, a wide scatter multiplies no list and its
			// strikes are bounds-checked against the map like any other tile, so it degrades to "most strikes
			// fell off the map" rather than a runaway cost.
			outcome.scatter_radius =
				std::max(scatter_radius_none, static_cast<int>(cell_int(record, "scatter_radius")));
			// Absent reads as the fallback 0, same coincidence as scatter_radius. Clamped to the wire's ceiling
			// like beat_step_ms - the resolver also clamps the SUM, since a legal step can overflow once
			// multiplied by the strike index.
			const int authored_strike_step_ms = static_cast<int>(cell_int(record, "strike_step_ms"));
			outcome.strike_step_ms = std::clamp(authored_strike_step_ms, strike_step_none_ms, max_beat_offset_ms);
			if (authored_strike_step_ms != outcome.strike_step_ms)
			{
				log::warning("spells: outcome {} authors strike_step_ms {} - clamped to {}. A beat offset "
				             "rides the wire as a u16, so a single strike's step cannot exceed the whole "
				             "field (.claude/design/plans/spells.md 4.48)",
				             outcome.id, authored_strike_step_ms, outcome.strike_step_ms);
			}
			// A corridor has no anchor to scatter around, so multi-strike on a line target is repaired rather
			// than dropped - the row's damage and corridor stay as authored, only the unhonourable pair is cut.
			if (is_multi_strike(outcome) &&
			    outcome.target == static_cast<int>(game::outcome_target::line_caster_to_target))
			{
				log::warning("spells: outcome {} authors strike_count {} / scatter_radius {} on a "
				             "line_caster_to_target - multi-strike scatters around ONE anchor point and a "
				             "corridor has none, so the pair is ignored and the row keeps its corridor "
				             "(.claude/design/plans/spells.md 4.48)",
				             outcome.id, outcome.strike_count, outcome.scatter_radius);
				outcome.strike_count = strike_count_single;
				outcome.scatter_radius = scatter_radius_none;
				// The stagger goes too - it describes rhythm between strikes, which one strike has none of.
				// The hit cap stays: a corridor is one strike and the cap binds there like anywhere else.
				outcome.strike_step_ms = strike_step_none_ms;
			}
			// A radius costs (2r+1)^2 tiles once on an area row, but at EVERY step on a corridor, and the
			// schema's only bound is radius >= 0 - so this is where an extra digit becomes a world loop that
			// never returns. Clamped rather than dropped.
			if (outcome.target == static_cast<int>(game::outcome_target::line_caster_to_target))
			{
				const int authored_line_splash = outcome.radius;
				outcome.radius = std::clamp(authored_line_splash, line_splash_none, max_line_splash_radius);
				if (authored_line_splash != outcome.radius)
				{
					log::warning("spells: outcome {} authors radius {} on a line_caster_to_target - clamped "
					             "to {}. A corridor pays a splash square at every step, so one square larger "
					             "than the whole beat schedule is a footprint no cast could draw "
					             "(.claude/design/plans/spells.md 4.50)",
					             outcome.id, authored_line_splash, outcome.radius);
				}
			}

			// Needs a presence test (migration 0084) because 0 is a legitimate authored value here ("impact
			// tile only") - trusting cell_int on an unmigrated world.db would silently strip every splash. The
			// fallback is 100, the identity, and the result is clamped since a percentage outside 0..100
			// either inverts the splash rule or heals.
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

			// Persistent ground fields (migration 0093; ground_fields.md 7): read unclamped and floored at 0
			// only. The bound that matters is on the cell PRODUCT, enforced at placement where a truncation can
			// be described; field_shape itself is not repaired here since guessing a shape lays real hazard
			// cells nobody authored - an unknown one is dropped by the validator below instead.
			outcome.field_shape = static_cast<int>(cell_int(record, "field_shape"));
			outcome.field_width = std::max(0, static_cast<int>(cell_int(record, "field_width")));
			outcome.field_height = std::max(0, static_cast<int>(cell_int(record, "field_height")));
			outcome.field_group = std::max(0, static_cast<int>(cell_int(record, "field_group")));
			// NULL reads as 0, which is the "no payload set" the validator refuses on a place_field row.
			outcome.field_outcome_set_id = static_cast<int>(cell_int(record, "field_outcome_set_id"));
			if (outcome.field_shape != field_shape_none)
			{
				// A wall is a line (width alone); a rect is the product - computed the way the placer does.
				const int authored_cells = outcome.field_shape == field_shape_wall
				                               ? outcome.field_width
				                               : outcome.field_width * outcome.field_height;
				if (authored_cells > max_field_cells)
				{
					log::warning("spells: outcome {} authors a {} field of {} cell(s) - placement stops at {}, "
					             "so the field will be TRUNCATED to the first {} tiles it reaches and will not "
					             "be the shape this row describes. Every cell is its own wire message "
					             "(.claude/design/plans/ground_fields.md 9)",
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
		// Field gate's second half: does each place_field row's payload set hold up? A separate pass because
		// it is cross-set - outcome_fault() cannot see whether the named set exists until every set is read.
		// The placement row is dropped, not the payload (the payload rows may be a legal set elsewhere).
		// Read-only first, then erase: a place_field row naming its own set as payload would have the
		// predicate reading the very vector remove_if is shuffling if done in one pass.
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
			// The weighted pick-one checked as a GROUP, the one shape the row-at-a-time validator cannot see: a
			// roll_group whose members all carry roll_weight 0 can never pick a winner. Rows are kept and the
			// fault is named at boot instead, since dropping them would not make the spell work either.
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
			// Presence, not value - same reason as the status/outcome checks above: 0 is a legal beat_step_ms
			// authoring choice, so the reader alone cannot tell "not migrated" from "authored flat".
			if (!spell_columns_checked)
			{
				spell_columns_checked = true;
				if (record.find("beat_step_ms") == record.end())
				{
					log::warning("spells: world.db spells has no 'beat_step_ms' column - every spell keeps the "
					             "OLD {} ms/tile ramp, so bolts stay slow and Blizzard's picture stays compressed "
					             "until world.db migration 0066 is applied (.claude/design/plans/spells.md 4.45)",
					             spell_beat_step_fallback_ms);
				}
				// Absent reads as uncapped, same as every row authors today - said at boot anyway so a spell
				// meant to cap its drops running uncapped is not a silent, unexplainable damage figure.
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
			// Legacy display column - overwritten after this loop by display_element_of(aspects) once the
			// damage model is seeded (world.db 0112; plans/spells.md 4.73b); survives as the unseeded fallback.
			spell.element = static_cast<int>(cell_int(record, "element"));
			spell.category = static_cast<int>(cell_int(record, "category"));
			spell.required_int = static_cast<int>(cell_int(record, "required_int"));
			spell.required_level = static_cast<int>(cell_int(record, "required_level"));
			// First requirement that is neither INT nor level (world.db 0096; plans/spells.md 4.50 item 8).
			// Absent reads as 0 = no requirement, exactly what all shipped rows mean, so no boot warning fires.
			spell.required_spirit = static_cast<int>(cell_int(record, "required_spirit"));
			spell.mana_cost = static_cast<int>(cell_int(record, "mana_cost"));
			spell.circle = static_cast<int>(cell_int(record, "circle"));
			spell.learnable = cell_int(record, "learnable") != 0;
			spell.buyable = cell_int(record, "buyable") != 0;
			spell.learn_cost = static_cast<int>(cell_int(record, "learn_cost"));
			spell.cast_ms = static_cast<int>(cell_int(record, "cast_ms"));
			spell.cooldown_ms = static_cast<int>(cell_int(record, "cooldown_ms"));
			// `spells.duration_ms` is not read - retired by world.db 0093 (spell_definition's comment says why).
			// Beat ramp (migration 0066): absent falls back to the 1999 cadence rather than to 0, since 0 means
			// "no ramp" here; a present value is clamped since the schema carries no upper-bound CHECK.
			const bool has_beat_step = record.find("beat_step_ms") != record.end();
			const int authored_beat_step_ms = has_beat_step
				                                  ? static_cast<int>(cell_int(record, "beat_step_ms"))
				                                  : spell_beat_step_fallback_ms;
			spell.beat_step_ms = std::clamp(authored_beat_step_ms, 0, max_beat_offset_ms);
			if (authored_beat_step_ms != spell.beat_step_ms)
			{
				log::warning("spells: '{}' (id {}) authors beat_step_ms {} - clamped to {}. The ramp rides the "
				             "wire as spell_beat.offset_ms, a u16, so a step outside 0..{} cannot describe even "
				             "a one-tile schedule (.claude/design/plans/spells.md 4.45)",
				             spell.spell_name, spell.id, authored_beat_step_ms, spell.beat_step_ms,
				             max_beat_offset_ms);
			}
			// Floored at load to at least view range (plans/spells.md 822: seeded 9, floored to
			// spell_view_range_tiles 13); cache_service.cpp floors the client's copy with the same constant so
			// the gate and the book cannot disagree.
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
			// migration 0073; floored, not clamped - a cap larger than one strike's footprint never binds.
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
			// Kept rather than dropped - a legitimate seeded state (cast gate refuses it, book greys it), and
			// dropping it would hide the spell from the client cache instead of visibly disabling it.
			if (spell.behaviour == static_cast<int>(game::spell_behaviour::unimplemented))
			{
				log::info("spells: '{}' (id {}) has no resolver yet - castable = no", spell.spell_name, spell.id);
			}
			// The authored zone-exemption flag can disagree with its outcomes (hard rule 9; plans/spells.md
			// 4.57) - the loader says so and disables nothing, since the author may have meant it. "Damaging"
			// covers a damage outcome and an apply_status rider ticking on an afflicting status (poison/burn).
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

		// Damage-type model and every spell's hit set (world.db 0112; plans/spells.md 4.73b). Read after the
		// spells since spell_aspects attaches to one. The forest is trusted only if it IS the 4.73b forest -
		// gated on data (does `aspects` hold the hidden `elemental` group), not a schema number.
		std::size_t dropped_aspects = 0;
		for (const hb::shared::db::row& record : world.select("aspects", {}, {}))
		{
			const int id = static_cast<int>(cell_int(record, "id"));
			if (id <= static_cast<int>(game::damage_type::none))
			{
				// `none` is reserved and never a row - a code at or below it matches nothing a hit could carry.
				++dropped_aspects;
				continue;
			}
			aspect_node node;
			node.internal_name = cell_text(record, "internal_name");
			node.parent_id = static_cast<int>(cell_int(record, "parent_id")); // NULL reads as 0, also a root
			m_aspects.emplace(id, std::move(node));
		}
		if (dropped_aspects > 0)
		{
			log::warning("spells: dropped {} aspect row(s) with an id at or below 'none' - a code of 0 names no "
			             "damage type a hit could carry",
			             dropped_aspects);
		}
		const auto parent_of = [this](int type_code) -> std::optional<int>
		{
			const auto node = m_aspects.find(type_code);
			return node != m_aspects.end() ? std::optional<int>(node->second.parent_id) : std::nullopt;
		};
		m_damage_model_seeded = game::damage_model_seeded(parent_of);

		if (!m_damage_model_seeded)
		{
			// Below 0112, the forest is not read at all - on an 0111 database it would close Lightning Bolt to
			// {electric, air} with no `magic` in it (the retired cast floor used to add it), leaving every spell
			// unprotected with no symptom until a ward was measured. Instead every spell carries
			// magic_pass_aspects(), which a ward keyed on either `magic` or `elemental` still catches. An
			// error, not a warning: the server is newer than its data and every element-keyed rule is inert.
			int schema = 0;
			for (const hb::shared::db::applied_migration& step : world.migration_history())
			{
				schema = std::max(schema, step.version);
			}
			for (auto& [spell_id, spell] : m_spells)
			{
				spell.aspects = game::magic_pass_aspects();
			}
			log::error("spells: world.db is at schema {} and holds no `elemental` damage group - this server's "
			           "damage model needs world.db {} (.claude/design/plans/spells.md 4.73b). Running DEGRADED: every "
			           "spell carries {{magic, elemental}} and shows its legacy spells.element, so Magic "
			           "Protection still reduces every spell and Berserk still doubles every swing, but no "
			           "element-keyed rule can match anything until the migration is applied",
			           schema, game::damage_model_world_schema);
		}
		else
		{
			// Cycle check, run once over the whole forest rather than per spell - the closure walk is
			// depth-bounded anyway and would otherwise just terminate quietly.
			for (const auto& [id, node] : m_aspects)
			{
				int current = node.parent_id;
				int depth = 0;
				bool dangling = false;
				while (current > static_cast<int>(game::damage_type::none) && depth < game::max_aspect_parent_depth)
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
					log::warning("spells: damage type '{}' (id {}) names a parent chain reaching id {}, which is "
					             "not in the forest - the ancestors past it are lost, so a modifier row on one of "
					             "them will not catch this type. SQLite's foreign key should have refused this",
					             node.internal_name, id, current);
				}
				else if (depth >= game::max_aspect_parent_depth)
				{
					log::warning("spells: damage type '{}' (id {}) has a parent chain deeper than {} - either the "
					             "forest grew past what this loader walks, or aspects.parent_id holds a CYCLE. The "
					             "walk is bounded so this cannot hang the boot, but the ancestors past the bound "
					             "are not carried (.claude/design/plans/spells.md 4.73b)",
					             node.internal_name, id, game::max_aspect_parent_depth);
				}
			}

			// The shape magic_pass_aspects()/melee_pass_aspects() assume, checked against the seeded rows: those
			// two are code, used where no row is consulted (the status tick, the three melee sites), so a
			// forest that re-parented `melee` or `elemental` would split data from what those hits carry.
			const auto expect_parent = [&parent_of](game::damage_type type, game::damage_type parent)
			{
				const std::optional<int> found = parent_of(static_cast<int>(type));
				if (!found.has_value() || *found != static_cast<int>(parent))
				{
					log::error("spells: world.db `aspects` does not place damage type {} under {} (it reads {}) - "
					           "the damage model (.claude/design/plans/spells.md 4.73b) requires that parent, and the "
					           "server's fixed hit sets for a swing and a status tick assume it",
					           static_cast<int>(type), static_cast<int>(parent),
					           found.has_value() ? std::to_string(*found) : std::string("no such row"));
				}
			};
			for (const game::damage_type element : game::all_elements)
			{
				expect_parent(element, game::damage_type::elemental);
			}
			expect_parent(game::damage_type::melee, game::damage_type::physical);
			expect_parent(game::damage_type::arrow, game::damage_type::physical);
			expect_parent(game::damage_type::physical, game::damage_type::none);
			expect_parent(game::damage_type::elemental, game::damage_type::none);

			// What each spell declares - many-to-many by construction, so a list per spell; the CLOSURE of it
			// is what gets stored.
			std::unordered_map<int, std::vector<int>> declared_by_spell;
			std::size_t dropped_spell_aspects = 0;
			for (const hb::shared::db::row& record : world.select("spell_aspects", {}, {}))
			{
				const int spell_id = static_cast<int>(cell_int(record, "spell_id"));
				const int aspect_id = static_cast<int>(cell_int(record, "aspect_id"));
				if (m_spells.find(spell_id) == m_spells.end() || m_aspects.find(aspect_id) == m_aspects.end())
				{
					// A dropped-to-zero spell becomes Magic, the safe direction - Magic Protection still reaches it.
					++dropped_spell_aspects;
					continue;
				}
				declared_by_spell[spell_id].push_back(aspect_id);
			}
			if (dropped_spell_aspects > 0)
			{
				log::warning("spells: dropped {} spell_aspects row(s) - an unknown spell_id, or a damage type the "
				             "forest does not hold. Neither can resolve to anything at hit time",
				             dropped_spell_aspects);
			}

			std::size_t defaulted_to_magic = 0;
			std::size_t relabelled = 0;
			std::array<std::size_t, game::all_elements.size()> shown_as{}; // indexed by damage_element's code
			for (auto& [spell_id, spell] : m_spells)
			{
				game::aspect_set carried;
				const auto declared = declared_by_spell.find(spell_id);
				if (declared != declared_by_spell.end())
				{
					for (const int aspect_id : declared->second)
					{
						// Each declaration judged on its own closure, so one bad row cannot poison a good one
						// beside it. A non-element declaration (melee/arrow/physical) is refused: a spell never
						// carries Physical (4.73b), and `physical` or `arrow` would misfire a melee-only ward.
						const game::aspect_set declared_closure = aspect_closure(m_aspects, {aspect_id});
						if (!game::is_elemental_pass(declared_closure))
						{
							log::warning("spells: '{}' (id {}) declares damage type {}, which is not an element - "
							             "a spell carries an element and never Physical (.claude/design/plans/spells.md "
							             "4.73b), so the declaration is IGNORED",
							             spell.spell_name, spell.id, aspect_id);
							continue;
						}
						// Cannot happen on any seeded row - said out loud since it would silently narrow a protection.
						if (!carried.add_all(declared_closure))
						{
							log::warning("spells: '{}' (id {}) declares damage type {} but its hit set is full at "
							             "{} - part of that closure is NOT carried, and a modifier row keyed on it "
							             "will not catch this spell (hb::shared::game::max_pass_aspects)",
							             spell.spell_name, spell.id, aspect_id, game::max_pass_aspects);
						}
					}
				}
				if (carried.empty())
				{
					// Magic is what a spell is when it names no other element (4.73); every 0112-seeded spell
					// declares one, so this counts authoring gaps, and it is the safe default either way.
					carried = game::magic_pass_aspects();
					++defaulted_to_magic;
				}
				spell.aspects = carried; // computed once, here; no damage path walks a parent again

				// A projection of the set, replacing the legacy column here rather than in the migration - the
				// client gates its damage number on this, so re-pointing it in SQL would have been a client
				// change shipped from the wrong side. Every spell_hit, field and cache row follow it.
				const game::damage_element shown = game::display_element_of(carried);
				std::size_t named_elements = 0;
				for (const game::damage_type element : game::all_elements)
				{
					if (element != game::damage_type::magic && carried.contains(element))
					{
						++named_elements;
					}
				}
				if (named_elements > 1)
				{
					log::warning("spells: '{}' (id {}) carries {} non-Magic elements but can display only one - it "
					             "shows code {}, the lowest, and the wards still judge every element it carries",
					             spell.spell_name, spell.id, named_elements, static_cast<int>(shown));
				}
				if (spell.element != static_cast<int>(shown))
				{
					++relabelled;
				}
				spell.element = static_cast<int>(shown);
				++shown_as[static_cast<std::size_t>(shown)];
			}
			if (defaulted_to_magic > 0)
			{
				log::warning("spells: {} spell(s) declare no element in world.db spell_aspects and are Magic by "
				             "default - every spell 0112 seeds declares one, so each is an authoring gap",
				             defaulted_to_magic);
			}
			const auto count_of = [&shown_as](game::damage_element element)
			{
				return shown_as[static_cast<std::size_t>(element)];
			};
			log::info("spells: damage model seeded ({} type node(s)) - spells by element: magic {}, earth {}, "
			          "lightning {}, fire {}, ice {}; {} now display differently from their legacy spells.element "
			          "(.claude/design/plans/spells.md 4.73b)",
			          m_aspects.size(), count_of(game::damage_element::magic), count_of(game::damage_element::earth),
			          count_of(game::damage_element::lightning), count_of(game::damage_element::fire),
			          count_of(game::damage_element::ice), relabelled);
		}

		// Keep every set, not just the ones a spell claimed - a field's payload set is owned by no spell, only
		// named by a place_field row, so it would otherwise be dropped here. Moved, since not read again below.
		for (auto& [set_id, list] : outcomes_by_set)
		{
			m_outcome_sets.emplace(set_id, std::move(list));
		}

		// Attach localized text from the unified localization table, routing only the 'spell' namespace. Keys
		// are '<identifier>.<entity>.<field>' and internal names carry no dots, so the key splits at first+last.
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

	// The closure - see spell_service.h. Adapts the catalog's forest to the shared walk
	// (hb::shared::game::aspect_closure_of, also used by cache_service) and unions the results.
	hb::shared::game::aspect_set spell_service::aspect_closure(
		const std::unordered_map<int, aspect_node>& forest, const std::vector<int>& declared)
	{
		namespace game = hb::shared::game;

		const auto parent_of = [&forest](int type_code) -> std::optional<int>
		{
			const auto node = forest.find(type_code);
			return node != forest.end() ? std::optional<int>(node->second.parent_id) : std::nullopt;
		};
		// No floor (plans/spells.md 4.73b): an empty declaration is an empty set. The union de-duplicates, so
		// two declared elements share one `elemental`.
		game::aspect_set carried;
		for (const int start : declared)
		{
			carried.add_all(game::aspect_closure_of(start, parent_of));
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

		// The conditional rule this test exists for (plans/spells.md 4.50 item 4): a cosmetic `none` row (like
		// Celebrating Light) must survive since it is the only shape that draws and applies nothing.
		spell_outcome_def firework;
		firework.kind = static_cast<int>(game::outcome_kind::none);
		firework.beat_mode = beat_mode_single_at_aim;
		check(sound(firework), "validator: a `none` outcome that draws one beat at the aim is legal");
		firework.beat_mode = beat_mode_per_tile;
		check(sound(firework), "validator: a `none` outcome that draws per tile is legal");

		// A `none` row that draws nothing is still dropped - the relaxation is for the picture, not the kind.
		spell_outcome_def inert;
		inert.kind = static_cast<int>(game::outcome_kind::none);
		inert.beat_mode = beat_mode_none;
		check(!sound(inert), "validator: a `none` outcome that draws nothing either is still dropped");
		check(!cosmetic_outcome_draws(beat_mode_none) && cosmetic_outcome_draws(beat_mode_per_tile) &&
		          cosmetic_outcome_draws(beat_mode_single_at_aim) &&
		          cosmetic_outcome_draws(beat_mode_direct_only),
		      "validator: `none` is legal exactly when its beat mode draws");
		// `direct_only` draws despite its name reading like a restriction - pinned rather than left to luck.
		firework.beat_mode = beat_mode_direct_only;
		check(sound(firework), "validator: a `none` outcome that draws its direct tiles only is legal");

		// The rest of the table, so a future edit to the `none` case cannot quietly loosen a neighbour. Each
		// is pinned both ways: the faulted shape refused, the sound shape accepted.
		spell_outcome_def damage;
		damage.kind = static_cast<int>(game::outcome_kind::damage);
		check(!sound(damage), "validator: a damage outcome with no magnitude is dropped");
		damage.magnitude_max = 10;
		check(sound(damage), "validator: a damage outcome with a magnitude is accepted");

		spell_outcome_def status;
		status.kind = static_cast<int>(game::outcome_kind::apply_status);
		check(!sound(status), "validator: apply_status without a status_effect_id is dropped");
		status.status_effect_id = 1;
		// 0 is the indefinite shape and must be accepted (user, 2026-09-08, Invisibility); a re-tightening to
		// `<= 0` would compile, pass everything else, and delete the spell at boot.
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

		// The hp asymmetry between the two pool kinds (plans/spells.md 4.50 item 5): restore-hp is a deliberate
		// redundancy against heal, but drain-hp is damage and lacks that path. Pinned in all four directions so
		// a symmetric over-tightening cannot delete the legal restore-hp authoring.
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

		// An item-only kind and an out-of-range one: `default:` is the only thing between a typo and a cast
		// that resolves nothing, since the schema carries no upper-bound CHECK on `kind`.
		spell_outcome_def feeding;
		feeding.kind = static_cast<int>(game::outcome_kind::satiate_hunger);
		check(!sound(feeding), "validator: satiate_hunger is an item outcome and is dropped on a spell");
		spell_outcome_def bogus;
		bogus.kind = 9999;
		check(!sound(bogus), "validator: an out-of-range kind is dropped");

		// Three kinds whose row parameterizes nothing, pinned so a later edit cannot invent a requirement and
		// silently drop three working spells.
		spell_outcome_def bare;
		bare.kind = static_cast<int>(game::outcome_kind::teleport);
		check(sound(bare), "validator: a teleport row needs no columns (Recall derives its destination)");
		bare.kind = static_cast<int>(game::outcome_kind::resurrect);
		check(sound(bare), "validator: a resurrect row needs no columns");
		bare.kind = static_cast<int>(game::outcome_kind::scan_vitals);
		check(sound(bare), "validator: a scan_vitals row needs no columns");

		// The counterweight to the three above: summon still needs its creature_id.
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

		const auto code = [](game::damage_type type) { return static_cast<int>(type); };
		const auto lookup_in = [](const std::unordered_map<int, aspect_node>& nodes)
		{
			return [&nodes](int type_code) -> std::optional<int>
			{
				const auto node = nodes.find(type_code);
				return node != nodes.end() ? std::optional<int>(node->second.parent_id) : std::nullopt;
			};
		};

		// The 0112 forest, as a fixture rather than read from a database - the contract the seed was written
		// against (plans/spells.md 4.73b), not a claim to be the seed (self_test_seeded_aspect_sets checks that).
		const std::unordered_map<int, aspect_node> forest = {
			{code(game::damage_type::earth), {"earth", code(game::damage_type::elemental)}},
			{code(game::damage_type::lightning), {"lightning", code(game::damage_type::elemental)}},
			{code(game::damage_type::fire), {"fire", code(game::damage_type::elemental)}},
			{code(game::damage_type::ice), {"ice", code(game::damage_type::elemental)}},
			{code(game::damage_type::magic), {"magic", code(game::damage_type::elemental)}},
			{code(game::damage_type::physical), {"physical", code(game::damage_type::none)}},
			{code(game::damage_type::arrow), {"arrow", code(game::damage_type::physical)}},
			{code(game::damage_type::melee), {"melee", code(game::damage_type::physical)}},
			{code(game::damage_type::elemental), {"elemental", code(game::damage_type::none)}},
		};
		const auto closure_of = [&forest](game::damage_type type)
		{
			return aspect_closure(forest, {static_cast<int>(type)});
		};

		// An element is itself and the hidden group, and nothing else.
		const game::aspect_set fire = closure_of(game::damage_type::fire);
		check(fire.size() == 2 && fire.contains(game::damage_type::fire) &&
		          fire.contains(game::damage_type::elemental),
		      "damage model: a declared `fire` carries exactly {fire, elemental}");
		// A quietly reinstated cast floor is invisible in every damage number - only this assertion catches it.
		check(!fire.contains(game::damage_type::magic),
		      "damage model: a Fire spell carries NO `magic` - the cast floor is retired (4.73b)");

		bool every_element_grouped = true;
		bool no_element_physical = true;
		for (const game::damage_type element : game::all_elements)
		{
			const game::aspect_set closed = closure_of(element);
			every_element_grouped = every_element_grouped && closed.contains(element) &&
			                        closed.contains(game::damage_type::elemental) && game::is_elemental_pass(closed);
			no_element_physical = no_element_physical && !closed.contains(game::damage_type::physical) &&
			                      !closed.contains(game::damage_type::melee) &&
			                      !closed.contains(game::damage_type::arrow);
		}
		check(every_element_grouped,
		      "damage model: all five elements close over `elemental`, so ONE row reaches every element");
		check(no_element_physical, "damage model: no element's closure carries `physical`, `melee` or `arrow`");

		// The double-dip guard, why the hidden group exists at all (4.73): five 50% rows would let a hit keep
		// 25%; one row on a group the set holds once keeps 50%.
		const game::aspect_set two =
			aspect_closure(forest, {code(game::damage_type::fire), code(game::damage_type::ice)});
		std::size_t group_entries = 0;
		for (const game::damage_type type : two)
		{
			if (type == game::damage_type::elemental)
			{
				++group_entries;
			}
		}
		check(two.size() == 3 && two.contains(game::damage_type::fire) && two.contains(game::damage_type::ice) &&
		          group_entries == 1,
		      "damage model: two declared elements share ONE `elemental` - a group row matches once, never twice");

		// --- THE CODE CONSTANTS ARE THE FOREST'S OWN CLOSURES ---
		check(closure_of(game::damage_type::melee).same_members(game::melee_pass_aspects()),
		      "damage model: `melee` closes to exactly melee_pass_aspects() - what a swing carries is the forest's");
		check(closure_of(game::damage_type::magic).same_members(game::magic_pass_aspects()),
		      "damage model: `magic` closes to exactly magic_pass_aspects() - the default and the tick are the "
		      "forest's");
		const game::aspect_set arrow = closure_of(game::damage_type::arrow);
		check(arrow.contains(game::damage_type::physical) && !arrow.contains(game::damage_type::elemental),
		      "damage model: `arrow` closes over `physical` and never over `elemental`");

		// --- WHAT A SPELL MAY DECLARE ---
		check(!game::is_elemental_pass(game::melee_pass_aspects()) && !game::is_elemental_pass(arrow) &&
		          !game::is_elemental_pass(closure_of(game::damage_type::physical)),
		      "damage model: a Physical closure - melee, arrow or physical itself - is refused as a spell's type");
		check(!game::is_elemental_pass(closure_of(game::damage_type::elemental)),
		      "damage model: the hidden group ALONE is refused - it names no element anybody could see");
		game::aspect_set mixed = fire;
		mixed.add(game::damage_type::physical);
		check(!game::is_elemental_pass(mixed),
		      "damage model: a set carrying `physical` is never a spell's, whatever element it also carries");
		check(!game::is_elemental_pass(game::aspect_set{}), "damage model: an empty set is not an elemental hit");
		// A retired code has no node in the 0112 forest, so a stale spell_aspects row fails safe (becomes Magic).
		const game::aspect_set stale = closure_of(game::damage_type::retired_electric);
		check(stale.size() == 1 && !game::is_elemental_pass(stale),
		      "damage model: a retired code declared against the 0112 forest is refused, not half-carried");

		// --- THE DISPLAY PROJECTION ---
		struct displayed_as
		{
			game::damage_type type;
			game::damage_element element;
			std::string_view what;
		};
		constexpr std::array<displayed_as, 5> displays = {{
			{game::damage_type::magic, game::damage_element::magic, "damage model: Magic displays as code 0"},
			{game::damage_type::earth, game::damage_element::earth, "damage model: Earth displays as code 1"},
			{game::damage_type::lightning, game::damage_element::lightning,
			 "damage model: Lightning displays as code 2"},
			{game::damage_type::fire, game::damage_element::fire, "damage model: Fire displays as code 3"},
			{game::damage_type::ice, game::damage_element::ice, "damage model: Ice displays as code 4"},
		}};
		for (const displayed_as& entry : displays)
		{
			check(game::display_element_of(closure_of(entry.type)) == entry.element, entry.what);
		}
		check(game::display_element_of(game::aspect_set{}) == game::damage_element::magic,
		      "damage model: a set naming no element displays as Magic - Magic is what names no other");
		check(game::display_element_of(two) == game::damage_element::fire,
		      "damage model: two elements display the LOWEST code (fire before ice), and the loader warns");
		game::aspect_set magic_and_fire = game::magic_pass_aspects();
		magic_and_fire.add_all(fire);
		check(game::display_element_of(magic_and_fire) == game::damage_element::fire,
		      "damage model: Magic loses to any other element on display");

		// 0111's forest, restated: every element a root, `magic` a root, sub-elements under them.
		const std::unordered_map<int, aspect_node> forest_0111 = {
			{code(game::damage_type::earth), {"earth", code(game::damage_type::none)}},
			{code(game::damage_type::lightning), {"air", code(game::damage_type::none)}},
			{code(game::damage_type::fire), {"fire", code(game::damage_type::none)}},
			{code(game::damage_type::ice), {"water", code(game::damage_type::none)}},
			{code(game::damage_type::physical), {"physical", code(game::damage_type::none)}},
			{code(game::damage_type::magic), {"magic", code(game::damage_type::none)}},
			{code(game::damage_type::retired_electric), {"electric", code(game::damage_type::lightning)}},
			{code(game::damage_type::retired_energy), {"energy", code(game::damage_type::magic)}},
			{code(game::damage_type::arrow), {"arrow", code(game::damage_type::physical)}},
		};
		const std::unordered_map<int, aspect_node> no_forest;
		check(game::damage_model_seeded(lookup_in(forest)), "damage model: the 0112 forest is detected as seeded");
		check(!game::damage_model_seeded(lookup_in(forest_0111)),
		      "damage model: an 0111 forest (no `elemental`) is detected as NOT seeded");
		check(!game::damage_model_seeded(lookup_in(no_forest)), "damage model: no forest at all is NOT seeded");
		// The trap, demonstrated: under 0111 Lightning Bolt's `electric` closes with neither `magic` nor
		// `elemental`, so a ward keyed on either misses it - why an unseeded database gets the fallback instead.
		const game::aspect_set trap = aspect_closure(forest_0111, {code(game::damage_type::retired_electric)});
		check(!trap.contains(game::damage_type::magic) && !trap.contains(game::damage_type::elemental),
		      "damage model: 0111's forest gives an electric spell neither `magic` nor `elemental` - the trap the "
		      "unseeded path refuses to read");
		const game::aspect_set fallback = game::magic_pass_aspects();
		check(fallback.size() == 2 && fallback.contains(game::damage_type::magic) &&
		          fallback.contains(game::damage_type::elemental),
		      "damage model: the unseeded fallback carries `magic` (0111's ward key) AND `elemental` (0112's), so "
		      "Magic Protection works on either");

		// --- NO FOREST, AND NO DECLARATION ---
		check(aspect_closure(no_forest, {}).empty() && aspect_closure(forest, {}).empty(),
		      "damage model: no declaration closes to an EMPTY set - the loader, not the walk, decides a spell is "
		      "Magic");
		const game::aspect_set orphan = aspect_closure(no_forest, {code(game::damage_type::fire)});
		check(orphan.size() == 1 && orphan.contains(game::damage_type::fire),
		      "damage model: a declared type with no forest still carries itself");
		check(!game::is_elemental_pass(orphan),
		      "damage model: a declared type with no forest is refused as a spell's type - nothing proves it is an "
		      "element");

		// A hostile parent chain terminates. SQLite cannot express "no cycles" in a CHECK, so no seeded row can
		// produce either case below; an unbounded walk would hang the boot.
		constexpr int hostile_a = 200;
		constexpr int hostile_b = 201;
		constexpr int hostile_self = 202;
		const std::unordered_map<int, aspect_node> cycle = {
			{hostile_a, {"a", hostile_b}},
			{hostile_b, {"b", hostile_a}},
			{hostile_self, {"self", hostile_self}},
		};
		check(aspect_closure(cycle, {hostile_a}).size() == 2,
		      "aspect closure: a two-node cycle terminates and carries each node once");
		check(aspect_closure(cycle, {hostile_self}).size() == 1,
		      "aspect closure: a self-parent terminates and adds itself once");
		// A chain longer than the bound - the honest cost of bounding it: ancestors past it are not carried.
		std::unordered_map<int, aspect_node> deep;
		constexpr int chain_base = 300;
		constexpr int chain_length = game::max_aspect_parent_depth + 4; // longer than the bound, on purpose
		for (int step = 0; step < chain_length; ++step)
		{
			// each links to the next; the last names a parent that does not exist, so only the bound ends it
			deep.emplace(chain_base + step, aspect_node{"deep", chain_base + step + 1});
		}
		const game::aspect_set walked = aspect_closure(deep, {chain_base});
		check(walked.size() <= game::max_pass_aspects,
		      "aspect closure: a chain deeper than the bound cannot overflow the hit set");
		check(walked.size() == static_cast<std::size_t>(game::max_aspect_parent_depth),
		      "aspect closure: the walk stops at exactly max_aspect_parent_depth entries");

		// --- THE RETIRED CODES, NAMED THROUGH THEIR ENUMERATORS RATHER THAN RESTATED AS NUMBERS ---
		constexpr std::array<game::damage_type, 8> retired = {
			game::damage_type::retired_poison, game::damage_type::retired_electric, game::damage_type::retired_blood,
			game::damage_type::retired_shadow, game::damage_type::retired_light,    game::damage_type::retired_energy,
			game::damage_type::retired_burn,   game::damage_type::retired_ice};
		constexpr std::array<game::damage_type, 9> contracted = {
			game::damage_type::earth,    game::damage_type::lightning, game::damage_type::fire,
			game::damage_type::ice,      game::damage_type::physical,  game::damage_type::magic,
			game::damage_type::arrow,    game::damage_type::melee,     game::damage_type::elemental};
		bool retired_read_retired = true;
		for (const game::damage_type type : retired)
		{
			retired_read_retired = retired_read_retired && game::is_retired_damage_type(type);
		}
		bool contracted_read_live = true;
		for (const game::damage_type type : contracted)
		{
			contracted_read_live = contracted_read_live && !game::is_retired_damage_type(type);
		}
		check(retired_read_retired, "damage model: all eight codes 0112 retired read as retired");
		check(contracted_read_live, "damage model: none of the nine contracted codes reads as retired");

		// --- THE SET'S OWN SEMANTICS, which the closure relies on and nothing else pins ---
		game::aspect_set set;
		check(set.size() == 0 && !set.contains(game::damage_type::magic),
		      "aspect set: a fresh set is empty and carries nothing");
		check(set.add(game::damage_type::fire) && set.size() == 1, "aspect set: add stores a type");
		check(set.add(game::damage_type::fire) && set.size() == 1,
		      "aspect set: adding the same type twice is a no-op, not an error");
		check(!set.add(game::damage_type::none) && set.size() == 1, "aspect set: `none` is never carried");
		game::aspect_set joined = closure_of(game::damage_type::fire);
		check(joined.add_all(closure_of(game::damage_type::ice)) && joined.size() == 3,
		      "aspect set: a union adds only what is missing");
		check(two.same_members(joined) && joined.same_members(two) && !joined.same_members(fire),
		      "aspect set: same_members ignores order and notices a difference in size");
		constexpr int synthetic_base = 400;
		for (std::size_t filled = set.size(); filled < game::max_pass_aspects; ++filled)
		{
			// codes 400+ name nothing; the set stores a code, it does not validate one
			set.add(static_cast<game::damage_type>(synthetic_base + static_cast<int>(filled)));
		}
		check(set.full() && set.size() == game::max_pass_aspects, "aspect set: it fills at its capacity");
		check(!set.add(game::damage_type::lightning), "aspect set: a full set REFUSES rather than overwriting");
		check(set.add(game::damage_type::fire), "aspect set: a full set still reports a type it already carries");
		check(!set.add_all(closure_of(game::damage_type::ice)),
		      "aspect set: a union into a full set reports the loss rather than hiding it");

		return check.ok();
	}

	bool spell_service::self_test_seeded_aspect_sets(const spell_service& spells)
	{
		namespace game = hb::shared::game;

		hb::shared::util::self_test_checks check;

		// Below 0112 the fallback is what gets asserted, not skipped - a database that is behind is not broken,
		// but the fallback is code and is what keeps every ward working on one.
		if (!spells.damage_model_seeded())
		{
			log::info("self-test skip: world.db holds no `elemental` damage group (needs schema {}) - asserting the "
			          "degraded fallback, not the seeded model",
			          game::damage_model_world_schema);
			bool every_spell_magic = true;
			for (const auto& [spell_id, spell] : spells.definitions())
			{
				every_spell_magic = every_spell_magic && spell.aspects.same_members(game::magic_pass_aspects());
			}
			check(every_spell_magic,
			      "damage model fallback: below 0112 every spell carries exactly {magic, elemental}, which a ward "
			      "keyed on either code catches");
			return check.ok();
		}

		// The contract, asked of the seeded forest by name - catches damage.h and world.db 0112 disagreeing,
		// since a drifted enum would still compile and read every row through the wrong name.
		struct contracted_node
		{
			game::damage_type type;
			std::string_view name;
			game::damage_type parent;
		};
		constexpr std::array<contracted_node, 9> contract = {{
			{game::damage_type::earth, "earth", game::damage_type::elemental},
			{game::damage_type::lightning, "lightning", game::damage_type::elemental},
			{game::damage_type::fire, "fire", game::damage_type::elemental},
			{game::damage_type::ice, "ice", game::damage_type::elemental},
			{game::damage_type::physical, "physical", game::damage_type::none},
			{game::damage_type::magic, "magic", game::damage_type::elemental},
			{game::damage_type::arrow, "arrow", game::damage_type::physical},
			{game::damage_type::melee, "melee", game::damage_type::physical},
			{game::damage_type::elemental, "elemental", game::damage_type::none},
		}};
		for (const contracted_node& entry : contract)
		{
			const auto node = spells.m_aspects.find(static_cast<int>(entry.type));
			const bool matches = node != spells.m_aspects.end() && node->second.internal_name == entry.name &&
			                     node->second.parent_id == static_cast<int>(entry.parent);
			check(matches, std::format("damage model seed: code {} is `{}` under code {} (damage.h == world.db 0112)",
			                           static_cast<int>(entry.type), entry.name, static_cast<int>(entry.parent))
			                   .c_str());
		}
		check(spells.aspect_count() == contract.size(),
		      "damage model seed: the forest holds exactly the nine contracted types - no retired code survived");
		check(aspect_closure(spells.m_aspects, {static_cast<int>(game::damage_type::melee)})
		          .same_members(game::melee_pass_aspects()),
		      "damage model seed: the SEEDED forest closes `melee` to exactly what a swing carries");
		check(aspect_closure(spells.m_aspects, {static_cast<int>(game::damage_type::magic)})
		          .same_members(game::magic_pass_aspects()),
		      "damage model seed: the SEEDED forest closes `magic` to exactly what a status tick carries");

		// --- NAMED SPELLS, read from the catalog. Each names a SPELL rather than an id, which world.db 0060 made
		//     unstable by reseeding `spells` onto auto-increment ---
		const auto carries = [&check, &spells](std::string_view spell_name, game::damage_type type, bool expected,
		                                       std::string_view what)
		{
			const spell_definition* spell = spells.definition_of_name(spell_name);
			if (spell == nullptr)
			{
				log::info("self-test skip: no spell '{}' in the catalog", spell_name);
				return;
			}
			check(spell->aspects.contains(type) == expected, what);
		};
		const auto displays = [&check, &spells](std::string_view spell_name, game::damage_element element,
		                                        std::string_view what)
		{
			const spell_definition* spell = spells.definition_of_name(spell_name);
			if (spell == nullptr)
			{
				log::info("self-test skip: no spell '{}' in the catalog", spell_name);
				return;
			}
			check(spell->element == static_cast<int>(element), what);
		};

		carries("fire_ball", game::damage_type::fire, true, "damage model seed: fire_ball carries `fire`");
		carries("fire_ball", game::damage_type::elemental, true,
		        "damage model seed: fire_ball carries `elemental`, which is how Magic Protection reaches it");
		carries("fire_ball", game::damage_type::magic, false,
		        "damage model seed: fire_ball carries NO `magic` - a Fireball is Fire, not Magic and Fire");
		displays("fire_ball", game::damage_element::fire, "damage model seed: fire_ball displays as Fire");
		carries("lightning_bolt", game::damage_type::lightning, true,
		        "damage model seed: lightning_bolt carries `lightning`");
		displays("lightning_bolt", game::damage_element::lightning,
		         "damage model seed: lightning_bolt displays as Lightning");
		carries("blizzard", game::damage_type::ice, true, "damage model seed: blizzard carries `ice`");
		displays("ice_storm", game::damage_element::ice, "damage model seed: ice_storm displays as Ice");
		carries("poison_cloud", game::damage_type::earth, true,
		        "damage model seed: poison_cloud carries `earth` - poison and impact share Earth (4.73)");
		displays("tremor", game::damage_element::earth, "damage model seed: tremor displays as Earth");

		// The thirteen spells 4.73 reclassified to Magic, by name - each still reads a non-zero legacy
		// `spells.element`, so a tidy-up that derived display from the column would silently regress this.
		constexpr std::array<std::string_view, 13> reclassified = {
			"heal",          "magic_missile",      "energy_bolt",       "cure",
			"summon_creature", "triple_energy_bolt", "energy_strike",   "scan",
			"resurrection",  "bloody_shock_wave",  "mass_magic_missile", "illusion_movement",
			"mass_illusion_movement"};
		for (const std::string_view spell_name : reclassified)
		{
			const spell_definition* spell = spells.definition_of_name(spell_name);
			if (spell == nullptr)
			{
				log::info("self-test skip: no spell '{}' in the catalog", spell_name);
				continue;
			}
			check(spell->aspects.same_members(game::magic_pass_aspects()) &&
			          spell->element == static_cast<int>(game::damage_element::magic),
			      std::format("damage model seed: {} carries {{magic, elemental}} and displays as Magic (4.73)",
			                  spell_name)
			          .c_str());
		}

		// --- EVERY SPELL, NOT A SAMPLE ---
		bool none_physical = true;
		bool all_elemental = true;
		bool display_projected = true;
		for (const auto& [spell_id, spell] : spells.definitions())
		{
			if (spell.aspects.contains(game::damage_type::physical) || spell.aspects.contains(game::damage_type::melee) ||
			    spell.aspects.contains(game::damage_type::arrow))
			{
				none_physical = false;
				log::warning("self-test: spell '{}' carries a Physical damage type", spell.spell_name);
			}
			if (!game::is_elemental_pass(spell.aspects))
			{
				all_elemental = false;
				log::warning("self-test: spell '{}' carries no element", spell.spell_name);
			}
			if (spell.element != static_cast<int>(game::display_element_of(spell.aspects)))
			{
				display_projected = false;
				log::warning("self-test: spell '{}' displays element {} but its set projects to {}", spell.spell_name,
				             spell.element, static_cast<int>(game::display_element_of(spell.aspects)));
			}
		}
		check(none_physical,
		      "damage model seed: NO spell carries `physical`, `melee` or `arrow` - neither Berserk nor Arrow "
		      "Protection can reach a cast");
		check(all_elemental,
		      "damage model seed: EVERY spell carries an element and `elemental` - Magic Protection can reach every "
		      "cast");
		check(display_projected,
		      "damage model seed: every spell displays the projection of its set, not the legacy column");

		return check.ok();
	}
#endif

} // namespace hb::server
