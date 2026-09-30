#include "shared/net/cache_service.h"

#include "shared/db/cell_readers.h"
#include "shared/game/damage.h"
#include "shared/game/dialogue.h"
#include "shared/game/item.h"
#include "shared/game/spell.h"
#include "shared/game/spell_magnitude.h"
#include "shared/net/cache_catalog_columns.h"
#include "shared/util/hash.h"
#include "shared/util/log.h"
#include "shared/util/self_test.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <initializer_list>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace hb::shared::net
{

	namespace
	{

		using hb::shared::db::cell_int;
		using hb::shared::db::cell_real;
		using hb::shared::db::cell_text;
		using hb::shared::db::row_set;
		using row_view = hb::shared::db::row_set::row_view;
		using outcome_column = spell_outcome_columns;
		using status_column = status_effect_columns;

		// a sweep's read time is logged in milliseconds
		inline constexpr double milliseconds_per_second = 1000.0;

		// resource ids >= 10 are the per-locale localization slices (structure resources are 1..9); mirrors the
		// numbering in the cache_resource enum (protocol.h).
		[[nodiscard]] constexpr bool is_localized(cache_resource resource)
		{
			return static_cast<std::uint16_t>(resource) >= 10;
		}

		// the localization key NAMESPACE a loc_* resource serves (the '<identifier>' segment of its keys). Mirrors
		// the namespaces authored in the unified localization table (shared/game/localization.h). Empty for a
		// non-localized resource.
		[[nodiscard]] std::string_view namespace_of(cache_resource resource)
		{
			switch (resource)
			{
			case cache_resource::loc_archetype: return "archetype";
			case cache_resource::loc_item: return "item";
			case cache_resource::loc_effect: return "effect";
			case cache_resource::loc_map: return "map";
			case cache_resource::loc_creature: return "creature";
			case cache_resource::loc_dialogue: return "dialogue";
			case cache_resource::loc_spell: return "spell";
			case cache_resource::loc_status: return "status_effect";
			case cache_resource::archetype_presets:
			default: return {};
			}
		}

		// one locale's localization rows, keyed by namespace (the key's segment before its first '.').
		using localization_by_namespace = std::unordered_map<std::string, std::vector<localization_row>>;

		// ONE READ of a locale's localization rows for every loc_* resource (db_off_tick P5; each resource used
		// to read all of them). Each namespace's rows are sorted by key, so the bytes and hash are stable.
		[[nodiscard]] localization_by_namespace load_localization(cache_catalog_reader& world,
		                                                          const std::string& locale, std::size_t& rows_read)
		{
			localization_by_namespace grouped;
			const row_set records =
				world.select("localization", column_list(localization_columns::names), {{"locale", locale}});
			rows_read += records.size();
			for (const row_view record : records)
			{
				std::string key = cell_text(record, localization_columns::key);
				const std::size_t separator = key.find('.');
				if (separator == std::string::npos || separator == 0)
				{
					continue; // no namespace, so no resource serves it
				}
				std::string name_space = key.substr(0, separator);
				localization_row row;
				row.key = std::move(key);
				row.text = cell_text(record, localization_columns::text);
				grouped[std::move(name_space)].push_back(std::move(row));
			}
			for (auto& [name_space, rows] : grouped)
			{
				std::sort(rows.begin(), rows.end(),
				          [](const localization_row& a, const localization_row& b) { return a.key < b.key; });
			}
			return grouped;
		}

		// the creation archetype presets (code + seven stats), validated against the creation rules and sorted by
		// name for a stable hash. This is the former login-server loader, moved here so the presets now travel the
		// cache instead of a bespoke login-response field. A malformed row is logged + skipped so a bad edit cannot
		// ship a broken preset; the name rides raw (localization is the loc_archetype resource's job).
		[[nodiscard]] std::vector<archetype_preset> load_archetype_presets(cache_catalog_reader& world)
		{
			constexpr int base = character_stat_base;
			constexpr int span_points = character_creation_points;
			using columns = archetype_preset_columns;
			static_assert(columns::names.size() == columns::first_stat + character_stat_count,
			              "archetype_preset_columns holds the code and one column per stat");

			std::vector<archetype_preset> presets;
			for (const row_view record : world.select("archetype_presets", column_list(columns::names), {}))
			{
				archetype_preset preset;
				preset.name = cell_text(record, columns::code);

				int sum = 0;
				bool valid = !preset.name.empty();
				for (std::size_t i = 0; i < character_stat_count; ++i)
				{
					const int value = static_cast<int>(cell_int(record, columns::first_stat + i));
					if (value < base || value > base + span_points)
					{
						valid = false;
					}
					preset.stats[i] = static_cast<std::uint16_t>(value);
					sum += value;
				}
				if (!valid || sum != character_stat_creation_sum)
				{
					log::warning("cache: archetype preset '{}' invalid (stat sum {} != {}) - skipped", preset.name,
					             sum, character_stat_creation_sum);
					continue;
				}
				presets.push_back(std::move(preset));
			}
			// sort by name BEFORE applying the cap, so the surviving subset (and thus the hash) is deterministic no
			// matter what order SQLite scanned the rows in - a truncate-before-sort would pick a scan-order-dependent
			// subset and hash differently across runs/machines for identical data.
			std::sort(presets.begin(), presets.end(),
			          [](const archetype_preset& a, const archetype_preset& b) { return a.name < b.name; });
			if (presets.size() > max_archetype_presets)
			{
				presets.resize(max_archetype_presets);
			}
			return presets;
		}

		// the item DEFINITIONS the client cache carries (display + enum codes + effect), with each item's effect
		// internal name baked in from item_effects so the client resolves the effect line without a second table.
		// Sorted by id for a stable hash. Server-authority columns (max_usage, is_equippable) are not projected.
		[[nodiscard]] std::vector<item_cache_row> load_items(cache_catalog_reader& world)
		{
			using effect_columns = item_effect_columns;
			using columns = item_columns;

			std::unordered_map<int, std::string> effect_names; // item_effects.id -> effect_name
			for (const row_view record : world.select("item_effects", column_list(effect_columns::names), {}))
			{
				effect_names.emplace(static_cast<int>(cell_int(record, effect_columns::id)),
				                     cell_text(record, effect_columns::effect_name));
			}

			std::vector<item_cache_row> rows;
			for (const row_view record : world.select("items", column_list(columns::names), {}))
			{
				item_cache_row row;
				row.id = static_cast<std::uint16_t>(cell_int(record, columns::id));
				row.item_name = cell_text(record, columns::item_name);
				row.display_id = static_cast<std::uint16_t>(cell_int(record, columns::display_id));
				row.equip_position = static_cast<std::uint16_t>(cell_int(record, columns::equip_position));
				row.material_type = static_cast<std::uint16_t>(cell_int(record, columns::material_type));
				row.item_type = static_cast<std::uint16_t>(cell_int(record, columns::item_type));
				row.item_sub_type = static_cast<std::uint16_t>(cell_int(record, columns::item_sub_type));
				row.effect_id = static_cast<std::uint16_t>(cell_int(record, columns::effect_id));
				row.effect_type = static_cast<std::uint16_t>(cell_int(record, columns::effect_type));
				row.effect_value1 = static_cast<std::int32_t>(cell_int(record, columns::effect_value1));
				row.effect_value2 = static_cast<std::int32_t>(cell_int(record, columns::effect_value2));
				row.max_stack = static_cast<std::int16_t>(cell_int(record, columns::max_stack));
				row.damage_min = static_cast<std::uint16_t>(cell_int(record, columns::damage_min));
				row.damage_max = static_cast<std::uint16_t>(cell_int(record, columns::damage_max));
				row.defense = static_cast<std::uint16_t>(cell_int(record, columns::defense));
				row.sex_restriction = static_cast<std::uint8_t>(cell_int(record, columns::sex_restriction));
				row.sell_price = static_cast<std::int32_t>(cell_int(record, columns::sell_price));
				row.buy_price = static_cast<std::int32_t>(cell_int(record, columns::buy_price));
				row.max_durability = static_cast<std::uint16_t>(std::max<std::int64_t>(0, cell_int(record, columns::max_durability)));
				// RULE (mirrors item_service): only armor or clothing carries defense; zero it on any other type so the
				// client never shows / sums defense on a non-defensive item.
				if (row.item_type != static_cast<std::uint16_t>(hb::shared::game::item_type::armor) &&
				    row.item_type != static_cast<std::uint16_t>(hb::shared::game::item_type::clothing))
				{
					row.defense = 0;
				}
				const auto eff = effect_names.find(static_cast<int>(row.effect_id));
				if (eff != effect_names.end())
				{
					row.effect_name = eff->second;
				}
				rows.push_back(std::move(row));
			}
			std::sort(rows.begin(), rows.end(),
			          [](const item_cache_row& a, const item_cache_row& b) { return a.id < b.id; });
			return rows;
		}

		// the creature TEMPLATES the client cache carries (template id -> art display_id + internal name). Sorted by
		// id for a stable hash. Gameplay stats (hp/damage/aggro/...) are server-only and not projected.
		[[nodiscard]] std::vector<creature_cache_row> load_creatures(cache_catalog_reader& world)
		{
			std::vector<creature_cache_row> rows;
			using columns = creature_columns;
			for (const row_view record : world.select("creatures", column_list(columns::names), {}))
			{
				creature_cache_row row;
				row.id = static_cast<std::uint16_t>(cell_int(record, columns::id));
				row.display_id = static_cast<std::uint16_t>(cell_int(record, columns::display_id));
				row.internal_name = cell_text(record, columns::internal_name);
				rows.push_back(std::move(row));
			}
			std::sort(rows.begin(), rows.end(),
			          [](const creature_cache_row& a, const creature_cache_row& b) { return a.id < b.id; });
			return rows;
		}

		// the NPC dialogue structure the client cache carries (offerings + greetings + talk nodes + choices, one
		// consistent snapshot). Every list is sorted by id so the blob bytes - and thus the hash - are stable
		// across runs and machines. Display text is NOT here (it is the loc_dialogue slice); internal_name rides
		// so the client can build the 'dialogue.*' localization keys.
		[[nodiscard]] npc_dialogue_cache load_npc_dialogue(cache_catalog_reader& world)
		{
			npc_dialogue_cache data;
			using offering = npc_offering_columns;
			for (const row_view record : world.select("npc_offerings", column_list(offering::names), {}))
			{
				npc_offering_row row;
				row.id = static_cast<std::uint32_t>(cell_int(record, offering::id));
				row.creature_id = static_cast<std::uint16_t>(cell_int(record, offering::creature_id));
				row.kind = static_cast<std::uint8_t>(cell_int(record, offering::kind));
				// THE WIRE'S ref_id IS THE ONE TYPED KEY THAT MATCHES `kind` (world.db split the single ref_id
				// column into talk_node_id / shop_id / spell_shop_id, standards wave 2026-09-16). Copying only
				// the matching column keeps the blob - and therefore the cache hash - byte-identical to what the
				// old column produced. The same kind -> column rule lives in server/dialogue_service.cpp
				// (offering_reference_column); shared/ cannot reach it, so the two are kept in step by hand.
				std::optional<hb::shared::db::column_index> column;
				switch (static_cast<hb::shared::game::offering_kind>(row.kind))
				{
				case hb::shared::game::offering_kind::talk:
					column = offering::talk_node_id;
					break;
				case hb::shared::game::offering_kind::shop:
					column = offering::shop_id;
					break;
				case hb::shared::game::offering_kind::spell_shop:
					column = offering::spell_shop_id;
					break;
				default:
					break; // quest / repair / unknown: no typed key, so the wire says 0 = none
				}
				row.ref_id = static_cast<std::uint32_t>(cell_int(record, column)); // no column or NULL -> 0
				row.sort_order = static_cast<std::uint16_t>(cell_int(record, offering::sort_order));
				data.offerings.push_back(row);
			}
			using greeting = npc_greeting_columns;
			for (const row_view record : world.select("npc_greetings", column_list(greeting::names), {}))
			{
				npc_greeting_row row;
				row.id = static_cast<std::uint32_t>(cell_int(record, greeting::id));
				row.creature_id = static_cast<std::uint16_t>(cell_int(record, greeting::creature_id));
				row.internal_name = cell_text(record, greeting::internal_name);
				data.greetings.push_back(std::move(row));
			}
			using node = npc_talk_node_columns;
			for (const row_view record : world.select("npc_talk_nodes", column_list(node::names), {}))
			{
				npc_talk_node_row row;
				row.id = static_cast<std::uint32_t>(cell_int(record, node::id));
				row.internal_name = cell_text(record, node::internal_name);
				data.nodes.push_back(std::move(row));
			}
			using choice = npc_talk_choice_columns;
			for (const row_view record : world.select("npc_talk_choices", column_list(choice::names), {}))
			{
				npc_talk_choice_row row;
				row.id = static_cast<std::uint32_t>(cell_int(record, choice::id));
				row.node_id = static_cast<std::uint32_t>(cell_int(record, choice::node_id));
				row.internal_name = cell_text(record, choice::internal_name);
				row.action = static_cast<std::uint8_t>(cell_int(record, choice::action));
				row.next_node_id = static_cast<std::uint32_t>(cell_int(record, choice::next_node_id)); // NULL reads as 0
				row.sort_order = static_cast<std::uint16_t>(cell_int(record, choice::sort_order));
				data.choices.push_back(std::move(row));
			}
			std::sort(data.offerings.begin(), data.offerings.end(),
			          [](const npc_offering_row& a, const npc_offering_row& b) { return a.id < b.id; });
			std::sort(data.greetings.begin(), data.greetings.end(),
			          [](const npc_greeting_row& a, const npc_greeting_row& b) { return a.id < b.id; });
			std::sort(data.nodes.begin(), data.nodes.end(),
			          [](const npc_talk_node_row& a, const npc_talk_node_row& b) { return a.id < b.id; });
			std::sort(data.choices.begin(), data.choices.end(),
			          [](const npc_talk_choice_row& a, const npc_talk_choice_row& b) { return a.id < b.id; });
			return data;
		}

		// the widest status duration spell_cache_row::tooltip_status_ms and tooltip_field_status_ms can carry (both are
		// u16). An authored duration above it is clamped rather than wrapped: a tooltip promising 65 s instead of 66 s
		// is a small lie, one promising 0.5 s is a different spell.
		inline constexpr std::int32_t tooltip_status_ms_max = 0xffff;

		// WHAT ONE OUTCOME SET LETS A TOOLTIP QUOTE. Factored out of the loader below - with the walk that fills
		// it - so both can be driven with SYNTHETIC records and no database at all; that seam is what
		// cache_service::self_test_spell_tooltip_projection pins.
		struct spell_tooltip_numbers
		{
			// THE SPELL'S HEADLINE BAND, and it is a MAGNITUDE rather than a damage - see spell_cache_row's contract
			// block for the precedence rule. AS AUTHORED, which is the whole of spells.md 4.74: nothing here is scaled
			// and the bonus stays in its own field, because the client computes each reader's own numbers from these
			// inputs with the function the server rolls with. Folding the bonus in first - which this used to do - puts
			// the formula's terms in the wrong order for every scaled row.
			hb::shared::game::magnitude_band magnitude;
			std::int32_t status_ms = 0; // the first `apply_status` row's duration_ms
			// THAT SAME `apply_status` ROW'S MAGNITUDE, when the status it lands really ticks (rider_tick_band), and the
			// zero band otherwise. One row feeds both, so {status_duration} and {status_tick_*} cannot describe two
			// different statuses.
			hb::shared::game::magnitude_band status_tick;
			// --- THE ONE HOP A FIELD SPELL NEEDS (world.db 0093/0094; ground_fields.md 7) ---
			//
			// A field spell's own set holds a single `place_field` row that carries NO magnitude of its own: the
			// numbers a player stands in live one hop away, on the set named by `field_outcome_set_id`. That is
			// exactly the distinction 0094 section 9 measured and worked around with literal prose, and following
			// the reference is the fix it reported as a server change.
			//
			// AND THE RIDER TRAVELS THE HOP TOO (spells.md 4.74). After world.db 0113 a Poison Cloud's payload holds
			// nothing BUT its venom and a Fire Wall's burns as well as striking, so the payload's `apply_status` row is
			// most of what a field does - and {status_duration} reads the SPELL's own set, which never holds it.
			std::int32_t field_duration_ms = 0; // the place_field row's own duration_ms = the field's LIFETIME
			hb::shared::game::magnitude_band field_magnitude;   // the PAYLOAD set's headline band, applied EACH TICK
			std::int32_t field_status_ms = 0;                   // the PAYLOAD set's rider duration
			hb::shared::game::magnitude_band field_status_tick; // the PAYLOAD set's rider magnitude, under the same gate
			int field_payload_set_id = 0; // the set every field_* number is copied from; 0 = this set places no field
			bool has_magnitude = false;
			bool has_status = false;
			bool has_field = false;
		};

		// IS THIS THE KIND OF OUTCOME WHOSE MAGNITUDE A TOOLTIP MAY QUOTE?
		//
		// FOUR KINDS, ONE BAND, and the widening is the whole point: `damage` was the only kind read here until
		// 2026-09-08, so a heal, a pool restore and a pool drain had no magnitude to show at all and a description
		// written as "Restores {damage_min}-{damage_max} health" printed literal braces at the player. world.db
		// migration 0059 recorded that gap in as many words and left five spells - Heal, Great Heal, Stamina
		// Recovery, Great Stamina Recovery, Stamina Drain - authored as prose because of it.
		//
		// `place_field` IS DELIBERATELY NOT ON THIS LIST even though it is the fifth kind that could claim a
		// magnitude. Its own magnitude columns are unread by the resolver and 0 on every authored row, and the
		// numbers a field spell wants are its PAYLOAD's - a different quantity, on a different set, in a different
		// unit (per tick, not per cast). It gets its own pair of fields rather than borrowing this one.
		[[nodiscard]] constexpr bool quotable_magnitude(hb::shared::game::outcome_kind kind)
		{
			namespace game = hb::shared::game;
			return kind == game::outcome_kind::damage || kind == game::outcome_kind::heal ||
			       kind == game::outcome_kind::restore_pool || kind == game::outcome_kind::drain_pool;
		}

		// status id -> its default_tick_ms: the half of "does this status tick" that a row does not carry. spell_service
		// loads the same column into status_effect_definition::default_tick_ms, which both resolvers fall back to.
		using status_tick_lookup = std::unordered_map<int, int>;

		// ONE ROW'S MAGNITUDE, AS AUTHORED: the six columns the server's roll reads, taken exactly as spell_service.cpp
		// loads them into spell_outcome_def - no clamp and no default - so the band a tooltip computes from and the band
		// the roll computes from are the same six numbers.
		[[nodiscard]] hb::shared::game::magnitude_band band_of_record(const row_view record)
		{
			hb::shared::game::magnitude_band band;
			band.magnitude_min = static_cast<int>(cell_int(record, outcome_column::magnitude_min));
			band.magnitude_max = static_cast<int>(cell_int(record, outcome_column::magnitude_max));
			band.magnitude_bonus = static_cast<int>(cell_int(record, outcome_column::magnitude_bonus));
			band.scale_stat = static_cast<hb::shared::game::stat_code>(cell_int(record, outcome_column::scale_stat));
			band.scale_floor = static_cast<int>(cell_int(record, outcome_column::scale_floor));
			band.scale_percent_per = cell_real(record, outcome_column::scale_percent_per);
			return band;
		}

		// THE PER-TICK BAND AN `apply_status` ROW LETS A TOOLTIP QUOTE - and the zero band unless a tick would really
		// take something. Gated exactly as the server gates it, on all three of its conditions:
		//
		//   the status is in the catalogue - both resolvers skip a row naming one that is not;
		//   the row authors a magnitude_max above 0 - both resolvers land the status with magnitude 0 otherwise, and the
		//   status sweep never ticks a magnitude of 0;
		//   the status TICKS - the row's own tick_ms, else the status's default_tick_ms, which is the fallback both
		//   resolvers apply before apply_status turns it into a tick interval.
		//
		// A NON-PERIODIC STATUS CARRYING A MAGNITUDE is why the third condition exists. Nothing ever reads that
		// magnitude, so quoting it "per tick" would promise a number that happens to nobody.
		[[nodiscard]] hb::shared::game::magnitude_band rider_tick_band(const row_view record,
		                                                               const status_tick_lookup& status_ticks)
		{
			const auto status = status_ticks.find(static_cast<int>(cell_int(record, outcome_column::status_effect_id)));
			if (status == status_ticks.end() || cell_int(record, outcome_column::magnitude_max) <= 0)
			{
				return {};
			}
			const int row_tick_ms = static_cast<int>(cell_int(record, outcome_column::tick_ms));
			const int tick_ms = row_tick_ms > 0 ? row_tick_ms : status->second;
			if (tick_ms <= 0)
			{
				return {};
			}
			return band_of_record(record);
		}

		// WALK ONE OUTCOME SET AND ANSWER WHAT A TOOLTIP MAY QUOTE FROM IT. `records` may arrive in any order:
		// it is ordered by `ordinal` here, so "first" means the same thing it means to a reader of the table, and
		// a caller cannot change the answer by handing the rows over in a different order.
		//
		// FIRST-WINS, ACROSS ALL FOUR MAGNITUDE KINDS TOGETHER. A set holding both a `damage` row and a `heal` row
		// - a drain that feeds the caster, say - shows whichever sits at the LOWER ordinal, and the author decides
		// which by putting it first. The alternative (damage always wins) would make `ordinal` stop meaning what
		// it says for one special case, and a single description cannot say "and also" anyway.
		[[nodiscard]] spell_tooltip_numbers scan_outcome_set(const std::vector<row_view>& records,
		                                                     const status_tick_lookup& status_ticks)
		{
			namespace game = hb::shared::game;

			std::vector<row_view> ordered = records;
			std::sort(ordered.begin(), ordered.end(),
			          [](const row_view a, const row_view b)
			          { return cell_int(a, outcome_column::ordinal) < cell_int(b, outcome_column::ordinal); });

			spell_tooltip_numbers numbers;
			for (const row_view record : ordered)
			{
				const auto kind = static_cast<game::outcome_kind>(cell_int(record, outcome_column::kind));
				if (quotable_magnitude(kind) && !numbers.has_magnitude)
				{
					numbers.magnitude = band_of_record(record);
					numbers.has_magnitude = true;
				}
				else if (kind == game::outcome_kind::apply_status && !numbers.has_status)
				{
					numbers.status_ms = static_cast<std::int32_t>(cell_int(record, outcome_column::duration_ms));
					numbers.status_tick = rider_tick_band(record, status_ticks);
					numbers.has_status = true;
				}
				else if (kind == game::outcome_kind::place_field && !numbers.has_field)
				{
					// THE LIFETIME IS ON THIS ROW AND NEVER ON THE SPELL (spell_service.h says so of the column
					// itself), so this duration_ms is the field's own and is NOT the `apply_status` duration above -
					// Poison Cloud's cloud hangs for 30 s while the venom it leaves bites for 8 s. Reading one for
					// the other is the mistake this branch exists to make impossible.
					numbers.field_duration_ms = static_cast<std::int32_t>(cell_int(record, outcome_column::duration_ms));
					numbers.field_payload_set_id = static_cast<int>(cell_int(record, outcome_column::field_outcome_set_id));
					numbers.has_field = true;
				}
			}
			return numbers;
		}

		// EVERY SET'S TOOLTIP NUMBERS, WITH THE FIELD PAYLOAD HOP FOLLOWED. Two passes, and they cannot be one:
		// a `place_field` row names a payload set that may be walked LATER than the set naming it, so the band to
		// copy is not known until every set has been scanned once.
		[[nodiscard]] std::unordered_map<int, spell_tooltip_numbers> project_spell_tooltips(
			const std::map<int, std::vector<row_view>>& by_set, const status_tick_lookup& status_ticks)
		{
			std::unordered_map<int, spell_tooltip_numbers> tooltips;
			tooltips.reserve(by_set.size());
			for (const auto& [set_id, records] : by_set)
			{
				tooltips.emplace(set_id, scan_outcome_set(records, status_ticks));
			}
			// PASS TWO READS ONLY WHAT PASS ONE WROTE. Every field_* number is written here and no pass-one number is,
			// so the copy cannot chain through a second field and the iteration order cannot change the answer.
			// (The boot validator refuses a `place_field` inside a payload set anyway - a field that re-places
			// itself every tick - but this holds without leaning on that.)
			for (auto& [set_id, numbers] : tooltips)
			{
				if (!numbers.has_field || numbers.field_payload_set_id == 0)
				{
					continue;
				}
				const auto payload = tooltips.find(numbers.field_payload_set_id);
				if (payload == tooltips.end())
				{
					continue; // a dangling reference; the boot validator warns about it and drops the row
				}
				numbers.field_magnitude = payload->second.magnitude;
				numbers.field_status_ms = payload->second.status_ms;
				numbers.field_status_tick = payload->second.status_tick;
			}
			return tooltips;
		}

		// --- THE DAMAGE-TYPE MODEL'S TWO PROJECTIONS INTO THE CACHE (world.db 0112; .claude/design/plans/spells.md 4.73b) ---
		//
		// A spell row's `element` and a status row's `magic_protection_pct` are both answers the model now gives,
		// and both used to be read straight off a key that 0112 made stale. They are derived here with the SAME
		// shared walk and the SAME gate spell_service uses (shared/game/damage.h), so the ink on a book row and the
		// number in a ward's tooltip cannot disagree with what the server's resolver judges.
		//
		// SILENT on purpose, like every other projection in this file: these loaders re-run on the cache recheck
		// timer, and spell_service already says at boot - once - everything that could be wrong with the forest.

		// world.db `aspects` as code -> parent (0 = a root). Empty on a database without the table.
		[[nodiscard]] std::unordered_map<int, int> load_aspect_parents(cache_catalog_reader& world)
		{
			std::unordered_map<int, int> parents;
			for (const row_view record : world.select("aspects", column_list(aspect_columns::names), {}))
			{
				const int id = static_cast<int>(cell_int(record, aspect_columns::id));
				if (id > static_cast<int>(hb::shared::game::damage_type::none))
				{
					parents.emplace(id, static_cast<int>(cell_int(record, aspect_columns::parent_id)));
				}
			}
			return parents;
		}

		// the parent-lookup shape hb::shared::game::aspect_closure_of and damage_model_seeded ask for
		[[nodiscard]] auto parent_lookup_over(const std::unordered_map<int, int>& parents)
		{
			return [&parents](int type_code) -> std::optional<int>
			{
				const auto found = parents.find(type_code);
				return found != parents.end() ? std::optional<int>(found->second) : std::nullopt;
			};
		}

		// WHAT ONE SPELL DISPLAYS AS, from its declared types - PURE, so self_test_spell_tooltip_projection can drive
		// both kinds of forest with synthetic rows. On a seeded forest it is display_element_of the union of every
		// declared ELEMENT's closure (a declaration that is not one is ignored, exactly as spell_service refuses it),
		// so a spell with none is Magic. Below 0112 the forest is not trusted - its closures carry no `elemental` -
		// and the row keeps the legacy `spells.element` column, byte for byte what it shipped before.
		[[nodiscard]] std::uint16_t project_spell_element(const std::unordered_map<int, int>& parents,
		                                                  const std::vector<int>& declared, std::int64_t legacy_element)
		{
			namespace game = hb::shared::game;

			const auto parent_of = parent_lookup_over(parents);
			if (!game::damage_model_seeded(parent_of))
			{
				return static_cast<std::uint16_t>(legacy_element);
			}
			game::aspect_set carried;
			for (const int type_code : declared)
			{
				const game::aspect_set closure = game::aspect_closure_of(type_code, parent_of);
				if (game::is_elemental_pass(closure))
				{
					carried.add_all(closure);
				}
			}
			return static_cast<std::uint16_t>(game::display_element_of(carried));
		}

		// WHICH status_effect_damage_modifiers ROW IS "MAGIC PROTECTION": the `elemental` row on a seeded forest,
		// where 0112 keys the ward, and the `magic` row below it, where 0080 put it. PURE, for the same reason.
		[[nodiscard]] hb::shared::game::damage_type magic_protection_type(const std::unordered_map<int, int>& parents)
		{
			namespace game = hb::shared::game;

			return game::damage_model_seeded(parent_lookup_over(parents)) ? game::damage_type::elemental
			                                                              : game::damage_type::magic;
		}

		// the SPELL definitions the client cache carries (.claude/design/plans/spells.md 4.32). Two things happen here
		// that do not happen for any other resource, and both are the point:
		//
		//   1. The TOOLTIP bands are RESOLVED from the spell's outcome set at cache-build time - the first
		//      magnitude-bearing outcome, the first `apply_status` outcome's duration and (when it ticks) its
		//      magnitude, and for a field spell the lifetime, band and rider that live one hop away on its payload
		//      set. Each band rides as its authored inputs, scaling included, so the client computes the READER'S own
		//      range (spells.md 4.74) without ever holding an outcome row; splash magnitudes and the permission
		//      columns still never reach it.
		//   2. area_x_tiles / area_y_tiles are projected because they are the CLIENT'S ground preview.
		//      spell_outcomes.radius - what the resolver actually reads - is deliberately NOT projected. Both
		//      carry a 3 for Blizzard and they are NOT the same number.
		//
		// Sorted by id for a stable hash.
		[[nodiscard]] std::vector<spell_cache_row> load_spells(cache_catalog_reader& world)
		{
			// NAMED COLUMNS, NOT SELECT *: the schema is built from the model (Schemata), so a binary and its
			// database always agree on the columns and a row is read by position. The rows stay in `outcomes`
			// and each set holds views of them, so nothing is copied.
			const row_set outcomes = world.select("spell_outcomes", column_list(outcome_column::names), {});
			std::map<int, std::vector<row_view>> by_set;
			for (const row_view record : outcomes)
			{
				by_set[static_cast<int>(cell_int(record, outcome_column::set_id))].push_back(record);
			}
			// WHICH STATUSES TICK, for the rider bands (rider_tick_band).
			status_tick_lookup status_ticks;
			for (const row_view record : world.select("status_effects", column_list(status_tick_columns::names), {}))
			{
				status_ticks.emplace(static_cast<int>(cell_int(record, status_tick_columns::id)),
				                     static_cast<int>(cell_int(record, status_tick_columns::default_tick_ms)));
			}
			const std::unordered_map<int, spell_tooltip_numbers> tooltips = project_spell_tooltips(by_set, status_ticks);

			// THE FOREST AND EVERY SPELL'S DECLARED TYPES, for the displayed element (project_spell_element). Read once
			// per rebuild beside the outcome rows, never per spell.
			const std::unordered_map<int, int> aspect_parents = load_aspect_parents(world);
			std::unordered_map<int, std::vector<int>> declared_by_spell;
			for (const row_view record : world.select("spell_aspects", column_list(spell_aspect_columns::names), {}))
			{
				declared_by_spell[static_cast<int>(cell_int(record, spell_aspect_columns::spell_id))].push_back(
					static_cast<int>(cell_int(record, spell_aspect_columns::aspect_id)));
			}
			const std::vector<int> nothing_declared;

			std::vector<spell_cache_row> rows;
			for (const row_view record : world.select("spells", column_list(spell_columns::names), {}))
			{
				spell_cache_row row;
				row.id = static_cast<std::uint16_t>(cell_int(record, spell_columns::id));
				row.spell_name = cell_text(record, spell_columns::spell_name);
				row.display_id = cell_text(record, spell_columns::display_id);
				row.behaviour = static_cast<std::uint16_t>(cell_int(record, spell_columns::behaviour));
				row.target_kind = static_cast<std::uint16_t>(cell_int(record, spell_columns::target_kind));
				row.area_shape = static_cast<std::uint16_t>(cell_int(record, spell_columns::area_shape));
				// THE DISPLAYED ELEMENT IS DERIVED, NOT READ (world.db 0112; spells.md 4.73b) - the projection of the
				// spell's declared types, with Magic as 0. `spells.element` is consulted only below 0112, and 0112 leaves
				// the column untouched precisely so a database that is behind still ships what it always shipped.
				const auto declared = declared_by_spell.find(static_cast<int>(cell_int(record, spell_columns::id)));
				row.element = project_spell_element(
					aspect_parents, declared != declared_by_spell.end() ? declared->second : nothing_declared,
					cell_int(record, spell_columns::element));
				row.category = static_cast<std::uint16_t>(cell_int(record, spell_columns::category));
				row.required_int = static_cast<std::uint16_t>(cell_int(record, spell_columns::required_int));
				row.required_level = static_cast<std::uint16_t>(cell_int(record, spell_columns::required_level));
				// THE THIRD GATE. spell_service.cpp reads this same column at the cast gate; until it was projected
				// the book had two of the three requirements and drew a spirit-gated spell as castable, which the
				// gate then refused. Projected for the same reason required_int is - so the row can grey itself and
				// say why - and enforced in exactly one place, which is still the server.
				row.required_spirit = static_cast<std::uint16_t>(cell_int(record, spell_columns::required_spirit));
				row.mana_cost = static_cast<std::int32_t>(cell_int(record, spell_columns::mana_cost));
				row.learn_cost = static_cast<std::int32_t>(cell_int(record, spell_columns::learn_cost));
				row.circle = static_cast<std::uint16_t>(cell_int(record, spell_columns::circle));
				row.cast_ms = static_cast<std::uint16_t>(cell_int(record, spell_columns::cast_ms));
				row.cooldown_ms = static_cast<std::uint16_t>(cell_int(record, spell_columns::cooldown_ms));
				// THE CAST-RANGE FLOOR, the client's half of it. The cast GATE floors the same column with the same
				// constant in server/spell_service.cpp; both must, or the book and ground preview promise a range
				// the gate does not honour (or the reverse).
				row.cast_range_tiles = static_cast<std::uint16_t>(
					std::max(static_cast<int>(cell_int(record, spell_columns::cast_range_tiles)),
					         hb::shared::game::spell_view_range_tiles));
				// THE VISIBLE FOOTPRINT, projected whole so the client can DERIVE its visual from the damage
				// data instead of authoring a size of its own (spells.md 4.33). The line geometry has to travel
				// or a corridor cannot be derived at all - area_x/area_y alone describe only the impact.
				row.area_x_tiles = static_cast<std::uint16_t>(cell_int(record, spell_columns::area_x_tiles));
				row.area_y_tiles = static_cast<std::uint16_t>(cell_int(record, spell_columns::area_y_tiles));
				row.line_start_tiles = static_cast<std::uint16_t>(cell_int(record, spell_columns::line_start_tiles));
				row.line_length_tiles = static_cast<std::uint16_t>(cell_int(record, spell_columns::line_length_tiles));
				row.line_width_tiles = static_cast<std::uint16_t>(cell_int(record, spell_columns::line_width_tiles));
				row.tick_count = static_cast<std::uint16_t>(cell_int(record, spell_columns::tick_count));
				row.tick_interval_ms = static_cast<std::uint16_t>(cell_int(record, spell_columns::tick_interval_ms));
				const auto found = tooltips.find(static_cast<int>(cell_int(record, spell_columns::outcome_set_id)));
				if (found != tooltips.end())
				{
					row.tooltip_magnitude = found->second.magnitude;
					row.tooltip_status_ms = static_cast<std::uint16_t>(
						std::clamp<std::int32_t>(found->second.status_ms, 0, tooltip_status_ms_max));
					row.tooltip_status_tick = found->second.status_tick;
					// THE FIELD BANDS STAY OFF THE HEADLINE. A field spell's own set has no magnitude-bearing row, so
					// tooltip_magnitude is the zero band for all six and the client binds no {damage_min} for them -
					// which is what keeps "per cast" and "per tick" from ever arriving under one token name.
					row.tooltip_field_duration_ms =
						static_cast<std::uint32_t>(std::max<std::int32_t>(0, found->second.field_duration_ms));
					row.tooltip_field_magnitude = found->second.field_magnitude;
					row.tooltip_field_status_ms = static_cast<std::uint16_t>(
						std::clamp<std::int32_t>(found->second.field_status_ms, 0, tooltip_status_ms_max));
					row.tooltip_field_status_tick = found->second.field_status_tick;
				}
				rows.push_back(std::move(row));
			}
			std::sort(rows.begin(), rows.end(),
			          [](const spell_cache_row& a, const spell_cache_row& b) { return a.id < b.id; });
			return rows;
		}

		// ONE world.db `status_effects` RECORD PROJECTED ONTO ITS CACHE ROW, factored out of the loader below so
		// it can be driven with SYNTHETIC records and no database at all. That seam exists for a reason:
		// cache_service::self_test_status_effect_projection pins it, and this projection is precisely the step
		// the two illusion flags were missing from while every other hop on their path - the struct field, the
		// codec, the column, the seeded row and the client's read - was present and correct.
		//
		// `magic_protection_pct` arrives ALREADY LOOKED UP because world.db 0078 moved it off this table onto
		// status_effect_damage_modifiers; everything else is read straight off the record.
		[[nodiscard]] status_effect_cache_row project_status_effect_row(const row_view record,
		                                                                int magic_protection_pct)
		{
			status_effect_cache_row row;
			row.id = static_cast<std::uint16_t>(cell_int(record, status_column::id));
			row.internal_name = cell_text(record, status_column::internal_name);
			row.display_id = cell_text(record, status_column::display_id); // NULL -> "" = no aura drawn
			row.positive = static_cast<std::uint8_t>(cell_int(record, status_column::positive) != 0 ? 1 : 0);
			row.defense_bonus = static_cast<std::int32_t>(cell_int(record, status_column::defense_bonus));
			// clamped to the same range the resolver applies, so the number a tooltip shows and the number a
			// hit is multiplied by can never disagree. SILENT here on purpose: an out-of-range row is warned
			// about ONCE at boot by spell_service, and this loader re-runs on every cache recheck timer - the
			// same fault repeated every few seconds would train the reader to ignore it.
			row.magic_protection_pct = static_cast<std::uint16_t>(
				std::clamp(magic_protection_pct, hb::shared::game::magic_protection_pct_none,
				           hb::shared::game::magic_protection_pct_immune));
			// THE THREE ILLUSION FLAGS (world.db `inverts_movement` 0101, `disguises_factions` 0103,
			// `masks_identity` 0106; spells.md 4.50 items 25-28). protocol.h says of each "Each mirrors a
			// world.db status_effects column of the same name" - this is that mirror, and until it was written
			// the fields shipped as their struct default 0 forever and all four Illusion spells landed
			// completely inert.
			//
			// NO PRESENCE TEST, and that is an argument rather than an omission. cell_int answers 0 for a NULL
			// - and 0 is exactly the neutral meaning of all three flags, "nobody is deceived". This is the same
			// reasoning spell_service.cpp makes for its own boolean columns, and it is NOT the reasoning the FACTOR
			// columns there get: a factor's neutral value is 1.0, which is not its type's zero. A boolean whose
			// neutral value IS zero needs nothing.
			//
			// Normalized to 0/1 rather than passed through: world.db CHECKs both columns IN (0, 1), but the wire
			// field is a boolean and a database older than a CHECK must not be able to put a 2 on it.
			row.disguises_factions = static_cast<std::uint8_t>(cell_int(record, status_column::disguises_factions) != 0 ? 1 : 0);
			row.inverts_movement = static_cast<std::uint8_t>(cell_int(record, status_column::inverts_movement) != 0 ? 1 : 0);
			// The same argument a third time (world.db 0106): a boolean whose neutral value is its type's zero
			// needs no presence test, and 0 here means "nobody's identity is masked".
			row.masks_identity = static_cast<std::uint8_t>(cell_int(record, status_column::masks_identity) != 0 ? 1 : 0);
			return row;
		}

		// the STATUS catalog the client cache carries (.claude/design/plans/spells.md 4.39). This resource is what turns
		// entity_status_effects' bare integer id into something a client can draw - before it existed the message
		// was received and could not be interpreted at all.
		//
		// The GATE columns are deliberately not projected: they are permissions and the server is their only
		// authority. Sorted by id for a stable hash.
		[[nodiscard]] std::vector<status_effect_cache_row> load_status_effects(cache_catalog_reader& world)
		{
			// THE MAGIC PROTECTION, GATHERED FIRST, because it no longer lives on status_effects: world.db 0078
			// moved every protection into status_effect_damage_modifiers, keyed by (status_effect_id, damage_type),
			// so the one number this blob carries has to be looked up rather than read off the row.
			//
			// ONLY THE MAGIC PROTECTION ROW TRAVELS, and that is deliberate rather than a first cut. Widening the blob
			// to per-type rows is a packet change that needs the client agent's agreement; the wire stays specific
			// while the storage becomes general, and the day a Fire Protection exists the two sides design it together.
			//
			// WHICH ROW THAT IS MOVED IN world.db 0112 (spells.md 4.73b). Magic Protection and Absolute Magic
			// Protection are keyed on the hidden `elemental` group now, not on `magic`, so reading `magic` here would
			// have shipped both tooltips a 0 - "turning aside 0%" under a ward that halves every spell.
			// magic_protection_type answers `elemental` on a seeded forest and `magic` below it.
			const int magic_protection_key = static_cast<int>(magic_protection_type(load_aspect_parents(world)));
			std::unordered_map<int, int> magic_protection_by_status;
			using modifier = status_effect_damage_modifier_columns;
			for (const row_view record : world.select("status_effect_damage_modifiers", column_list(modifier::names), {}))
			{
				if (static_cast<int>(cell_int(record, modifier::damage_type)) != magic_protection_key)
				{
					continue;
				}
				magic_protection_by_status[static_cast<int>(cell_int(record, modifier::status_effect_id))] =
					static_cast<int>(cell_int(record, modifier::protection_pct));
			}

			std::vector<status_effect_cache_row> rows;
			for (const row_view record : world.select("status_effects", column_list(status_column::names), {}))
			{
				// SPARSE: a status with no Magic Protection row protects against nothing, which is the default and the safe
				// direction - never immunity.
				const auto protection =
					magic_protection_by_status.find(static_cast<int>(cell_int(record, status_column::id)));
				rows.push_back(project_status_effect_row(record,
				                                         protection != magic_protection_by_status.end()
				                                             ? protection->second
				                                             : hb::shared::game::magic_protection_pct_none));
			}
			std::sort(rows.begin(), rows.end(),
			          [](const status_effect_cache_row& a, const status_effect_cache_row& b) { return a.id < b.id; });
			return rows;
		}

		// serialize one locale-free STRUCTURE resource to its canonical bytes (each has its own loader + codec).
		// Returns an empty blob for an unknown structure resource (never happens with the registered owned set).
		[[nodiscard]] std::vector<std::uint8_t> serialize_structure(cache_catalog_reader& world,
		                                                            cache_resource resource)
		{
			switch (resource)
			{
			case cache_resource::archetype_presets: return serialize_archetype_blob(load_archetype_presets(world));
			case cache_resource::items: return serialize_items_blob(load_items(world));
			case cache_resource::creatures: return serialize_creatures_blob(load_creatures(world));
			case cache_resource::npc_dialogue: return serialize_npc_dialogue_blob(load_npc_dialogue(world));
			case cache_resource::spells: return serialize_spells_blob(load_spells(world));
			case cache_resource::status_effects: return serialize_status_effects_blob(load_status_effects(world));
			default: return {};
			}
		}

	} // namespace

	cache_service::resource_entry cache_service::make_entry(std::vector<std::uint8_t> bytes)
	{
		resource_entry entry;
		entry.bytes = std::move(bytes);
		entry.hash = util::fnv1a_64(entry.bytes);
		return entry;
	}

	cache_catalog_reader::cache_catalog_reader(hb::shared::db::database& world) : m_world(world)
	{
	}

	hb::shared::db::row_set cache_catalog_reader::select(const std::string& table,
	                                                     const std::vector<std::string>& columns,
	                                                     const hb::shared::db::where& condition)
	{
		++m_statements;
		hb::shared::db::row_set rows = m_world.select_rows(table, columns, condition);
		if (m_world.last_failure().kind != hb::shared::db::failure_kind::none)
		{
			m_failed = true;
		}
		return rows;
	}

	bool cache_service::load(hb::shared::db::database& world, std::span<const cache_resource> owned,
	                         std::span<const std::string> locales)
	{
		m_owned.assign(owned.begin(), owned.end());
		m_locales.assign(locales.begin(), locales.end());
		m_entries.clear();
		rebuilt_set loaded = rebuild_all(world, m_owned, m_locales);
		if (!loaded.trusted)
		{
			log::warning("cache: a catalog read failed while loading (logged above) - serving what was read until "
			             "the next sweep, in {:.0f}s",
			             cache_recheck_interval_seconds);
		}
		for (rebuilt_resource& resource : loaded.resources)
		{
			for (auto& [locale, entry] : resource.entries)
			{
				m_entries.emplace(std::make_pair(resource.resource, locale), std::move(entry));
			}
		}

		log::info("cache: serving {} resource(s) across {} locale(s) - {} entr(y/ies), {} byte(s), read in "
		          "{:.1f} ms ({} statement(s), {} localization row(s))",
		          m_owned.size(), m_locales.size(), m_entries.size(), total_bytes(),
		          loaded.read_seconds * milliseconds_per_second, loaded.statements, loaded.localization_rows);
		return true;
	}

	std::size_t cache_service::total_bytes() const
	{
		std::size_t bytes = 0;
		for (const auto& [key, entry] : m_entries)
		{
			bytes += entry.bytes.size();
		}
		return bytes;
	}

	cache_sync_response cache_service::handle(const cache_sync_request& request) const
	{
		cache_sync_response response;
		response.resources.reserve(request.resources.size());
		for (const cache_sync_request::entry& requested : request.resources)
		{
			cache_sync_response::entry out;
			out.resource = requested.resource;
			const cache_resource resource = static_cast<cache_resource>(requested.resource);
			const std::string locale = is_localized(resource) ? request.locale : std::string();
			const auto found = m_entries.find({resource, locale});
			if (found != m_entries.end())
			{
				out.server_hash = found->second.hash;
				out.changed = requested.client_hash != found->second.hash;
				if (out.changed)
				{
					out.bytes = found->second.bytes;
				}
			}
			// a resource this service does not own stays changed=false / hash 0: the client keeps its copy and
			// fetches it from the server/phase that is its authority.
			response.resources.push_back(std::move(out));
		}
		return response;
	}

	cache_service::rebuilt_set cache_service::rebuild_all(hb::shared::db::database& world,
	                                                      std::span<const cache_resource> owned,
	                                                      std::span<const std::string> locales)
	{
		const auto started = std::chrono::steady_clock::now();
		cache_catalog_reader reader(world);
		rebuilt_set rebuilt;

		// every locale's rows, read once, before any loc_* resource is built from them
		std::unordered_map<std::string, localization_by_namespace> localization;
		if (std::any_of(owned.begin(), owned.end(), is_localized))
		{
			for (const std::string& locale : locales)
			{
				localization.emplace(locale, load_localization(reader, locale, rebuilt.localization_rows));
			}
		}

		const std::vector<localization_row> no_rows;
		rebuilt.resources.reserve(owned.size());
		for (const cache_resource resource : owned)
		{
			rebuilt_resource built;
			built.resource = resource;
			if (!is_localized(resource))
			{
				built.entries.emplace_back(std::string(), make_entry(serialize_structure(reader, resource)));
				rebuilt.resources.push_back(std::move(built));
				continue;
			}
			// ALL OF A RESOURCE'S LOCALES TOGETHER, so `changed` means its data moved in any of them.
			const std::string name_space(namespace_of(resource));
			for (const std::string& locale : locales)
			{
				const localization_by_namespace& grouped = localization[locale];
				const auto rows = grouped.find(name_space);
				built.entries.emplace_back(
					locale, make_entry(serialize_localization_blob(rows != grouped.end() ? rows->second : no_rows)));
			}
			rebuilt.resources.push_back(std::move(built));
		}

		rebuilt.trusted = !reader.failed();
		rebuilt.statements = reader.statements();
		rebuilt.read_seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
		return rebuilt;
	}

	std::vector<cache_update> cache_service::apply_rebuild_all(rebuilt_set rebuilt, const std::string& push_locale)
	{
		std::vector<cache_update> updates;
		for (rebuilt_resource& resource : rebuilt.resources)
		{
			std::optional<cache_update> update = apply_rebuild(std::move(resource), push_locale);
			if (update.has_value())
			{
				updates.push_back(std::move(*update));
			}
		}
		return updates;
	}

	std::optional<cache_update> cache_service::apply_rebuild(rebuilt_resource rebuilt, const std::string& push_locale)
	{
		bool changed = false;
		for (auto& [locale, entry] : rebuilt.entries)
		{
			const auto key = std::make_pair(rebuilt.resource, locale);
			const auto previous = m_entries.find(key);
			if (previous == m_entries.end() || previous->second.hash != entry.hash)
			{
				changed = true;
			}
			m_entries[key] = std::move(entry);
		}
		if (!changed)
		{
			return std::nullopt; // the common case: no data edit since this resource's last pass
		}

		const std::string locale = is_localized(rebuilt.resource) ? push_locale : std::string();
		const auto found = m_entries.find({rebuilt.resource, locale});
		if (found == m_entries.end())
		{
			return std::nullopt; // the pushed locale is not one this service loaded; nothing to send
		}
		cache_update update;
		update.resource = static_cast<std::uint16_t>(rebuilt.resource);
		update.server_hash = found->second.hash;
		update.bytes = found->second.bytes;
		return update;
	}

#ifdef DEF_CLAUDE_TESTING
	bool cache_service::self_test_status_effect_projection()
	{
		hb::shared::util::self_test_checks check;

		// --- WHICH ROW IS MAGIC PROTECTION (world.db 0112; spells.md 4.73b) ---
		//
		// The tooltip number is read off ONE modifier row, and 0112 moved that row from `magic` to `elemental`.
		// Reading the old key on a new database ships "0%" under a ward that halves every spell, and reading the
		// new key on an old database does the same - so both directions are pinned.
		{
			namespace game = hb::shared::game;
			const std::unordered_map<int, int> parents_0112 = {
				{static_cast<int>(game::damage_type::magic), static_cast<int>(game::damage_type::elemental)},
				{static_cast<int>(game::damage_type::fire), static_cast<int>(game::damage_type::elemental)},
				{static_cast<int>(game::damage_type::elemental), static_cast<int>(game::damage_type::none)}};
			const std::unordered_map<int, int> parents_0111 = {
				{static_cast<int>(game::damage_type::magic), static_cast<int>(game::damage_type::none)},
				{static_cast<int>(game::damage_type::retired_energy), static_cast<int>(game::damage_type::magic)}};
			check(magic_protection_type(parents_0112) == game::damage_type::elemental,
			      "status projection: on a 0112 forest the tooltip's Magic Protection is the `elemental` row");
			check(magic_protection_type(parents_0111) == game::damage_type::magic,
			      "status projection: below 0112 the tooltip's Magic Protection is still the `magic` row");
			check(magic_protection_type({}) == game::damage_type::magic,
			      "status projection: with no forest at all the tooltip reads the `magic` row, as before 0111");
		}

		// one synthetic status_effects row, as a one-row set; the flags named are set, and a flag left out is
		// NULL, which cell_int reads as 0 - what a column a database had not been migrated to yet used to read.
		const auto seeded = [](std::initializer_list<std::pair<std::string_view, std::int64_t>> flags)
		{
			using columns = status_column;
			row_set table(column_list(columns::names));
			std::vector<hb::shared::db::value> cells(columns::names.size(), nullptr);
			cells[columns::id] = static_cast<std::int64_t>(17);
			cells[columns::internal_name] = std::string("illusion_movement");
			cells[columns::display_id] = std::string("aura_illusion");
			cells[columns::positive] = static_cast<std::int64_t>(0);
			cells[columns::defense_bonus] = static_cast<std::int64_t>(3);
			for (const auto& [name, flag] : flags)
			{
				cells[table.column(name)] = flag;
			}
			table.append(std::move(cells));
			return table;
		};
		constexpr int protection_none = hb::shared::game::magic_protection_pct_none;

		// --- THE UNSET RECORD, WHICH IS THE WHOLE NO-PRESENCE-TEST ARGUMENT ---
		//
		// A flag that was never set is NULL (once, a column the database lacked). The projection must answer 0
		// for all three, because 0 is not merely "the default" - it is the neutral BEHAVIOUR, "nobody is
		// deceived". This is the assertion that says the reads are safe without a presence guard, and it is the
		// line that would fail first if a later edit made either flag's neutral value something other than 0.
		const status_effect_cache_row unmigrated = project_status_effect_row(seeded({})[0], protection_none);
		check(unmigrated.disguises_factions == 0 && unmigrated.inverts_movement == 0 &&
		          unmigrated.masks_identity == 0,
		      "status projection: a record with every illusion flag unset reads 0 (the neutral meaning)");

		// --- AND A SEEDED 1 REACHES THE ROW, WHICH IS THE BUG THIS TEST WAS WRITTEN FOR ---
		//
		// Pinned SEPARATELY per flag, in both directions, because the failure the loader actually had was not
		// a wrong value - it was no read at all, and a single both-flags-set case would also pass if one of
		// the two reads were later deleted or if both were wired to the same column.
		const status_effect_cache_row disguise = project_status_effect_row(
			seeded({{"disguises_factions", 1}, {"inverts_movement", 0}, {"masks_identity", 0}})[0],
			protection_none);
		check(disguise.disguises_factions == 1 && disguise.inverts_movement == 0 &&
		          disguise.masks_identity == 0,
		      "status projection: a seeded disguises_factions reaches the cache row, and only it");
		const status_effect_cache_row mirrored = project_status_effect_row(
			seeded({{"disguises_factions", 0}, {"inverts_movement", 1}, {"masks_identity", 0}})[0],
			protection_none);
		check(mirrored.inverts_movement == 1 && mirrored.disguises_factions == 0 &&
		          mirrored.masks_identity == 0,
		      "status projection: a seeded inverts_movement reaches the cache row, and only it");
		// world.db 0106. Pinned in isolation for the same reason the other two are - the failure this whole
		// self-test exists for was a MISSING READ, and a case that set several flags at once would still pass
		// with one of the reads deleted or two of them wired to the same column.
		const status_effect_cache_row masked = project_status_effect_row(
			seeded({{"disguises_factions", 0}, {"inverts_movement", 0}, {"masks_identity", 1}})[0],
			protection_none);
		check(masked.masks_identity == 1 && masked.disguises_factions == 0 && masked.inverts_movement == 0,
		      "status projection: a seeded masks_identity reaches the cache row, and only it");
		// THE SHAPE 0106 ACTUALLY SEEDS ON `illusion` (16), and the reason masks_identity is a second flag
		// rather than a wider enum on the first: Illusion is a strict SUPERSET of Confusion (the 1999 notify
		// strings, Client/Game.cpp:39302-39318), so the two flags must COMPOSE on one row. A projection that
		// treated them as alternatives would pass every isolated case above and still break the actual seed.
		const status_effect_cache_row illusion = project_status_effect_row(
			seeded({{"disguises_factions", 1}, {"inverts_movement", 0}, {"masks_identity", 1}})[0],
			protection_none);
		check(illusion.disguises_factions == 1 && illusion.masks_identity == 1,
		      "status projection: illusion's disguises_factions and masks_identity compose on one row");
		const status_effect_cache_row honest = project_status_effect_row(
			seeded({{"disguises_factions", 0}, {"inverts_movement", 0}, {"masks_identity", 0}})[0],
			protection_none);
		check(honest.disguises_factions == 0 && honest.inverts_movement == 0 && honest.masks_identity == 0,
		      "status projection: an explicitly 0 illusion column stays 0");

		// A value world.db's CHECK forbids but an older database can still hold. The wire field is a boolean;
		// anything non-zero must arrive as exactly 1 rather than travelling as itself.
		const status_effect_cache_row odd = project_status_effect_row(
			seeded({{"disguises_factions", 2}, {"inverts_movement", -1}, {"masks_identity", 7}})[0],
			protection_none);
		check(odd.disguises_factions == 1 && odd.inverts_movement == 1 && odd.masks_identity == 1,
		      "status projection: a non-zero illusion column normalizes to exactly 1");

		// --- THE SIX FIELDS THAT WERE ALREADY THERE, so appending two did not disturb a neighbour ---
		check(disguise.id == 17 && disguise.internal_name == "illusion_movement" &&
		          disguise.display_id == "aura_illusion" && disguise.positive == 0 &&
		          disguise.defense_bonus == 3,
		      "status projection: the six pre-existing fields still project unchanged");
		const status_effect_cache_row protected_row = project_status_effect_row(seeded({})[0], 250);
		check(protected_row.magic_protection_pct == hb::shared::game::magic_protection_pct_immune,
		      "status projection: magic protection is still clamped to the resolver's range");

		// --- THE LAST HOP: THE BYTES A CLIENT ACTUALLY PARSES ---
		//
		// The projection being right is only half the path. This runs the row through the same codec the cache
		// blob uses and reads it back, so the three flags are pinned at their real offsets - appended after
		// magic_protection_pct, three trailing u8 in declaration order (disguises_factions, inverts_movement,
		// masks_identity). A codec edit that inserted a field ahead of them, or dropped one of the three
		// reads, would leave the loader correct and the client still deceived by nothing.
		//
		// AND THE SIZE IS ASSERTED, not merely the values, because this row is SHARED CODE THAT LINKS INTO
		// THE WORLD SERVER: widening it is a packet-contract change. On 2026-09-08 a client-only widening
		// left the server writing narrow rows, the client's parser ran off the end and returned {}, and the
		// status catalogue went from 18 rows to 0 with no error anywhere. A round trip alone cannot see that
		// - both halves of it move together - so the byte count is written down here as the number the other
		// side must parse.
		status_effect_cache_row both = disguise;
		both.inverts_movement = 1;
		both.masks_identity = 1;
		both.magic_protection_pct = 40;
		const std::vector<std::uint8_t> blob = serialize_status_effects_blob({both});
		// u16 count + u16 id + two length-prefixed strings + u8 positive + i32 defense + u16 protection +
		// three u8 flags. The strings are what they are seeded as above, so this is an exact number.
		const std::size_t expected_bytes = sizeof(std::uint16_t) + sizeof(std::uint16_t) +
		                                   sizeof(std::uint16_t) + both.internal_name.size() +
		                                   sizeof(std::uint16_t) + both.display_id.size() +
		                                   sizeof(std::uint8_t) + sizeof(std::int32_t) +
		                                   sizeof(std::uint16_t) + 3 * sizeof(std::uint8_t);
		check(blob.size() == expected_bytes,
		      "status blob: one row is exactly the three-flag byte layout the client must parse");
		const std::vector<status_effect_cache_row> parsed = parse_status_effects_blob(blob);
		check(parsed.size() == 1, "status blob: one row in, one row out");
		if (parsed.size() == 1)
		{
			check(parsed.front().disguises_factions == 1 && parsed.front().inverts_movement == 1 &&
			          parsed.front().masks_identity == 1,
			      "status blob: all three illusion flags survive the round trip to the client's parser");
			check(parsed.front().id == both.id && parsed.front().internal_name == both.internal_name &&
			          parsed.front().display_id == both.display_id &&
			          parsed.front().positive == both.positive &&
			          parsed.front().defense_bonus == both.defense_bonus &&
			          parsed.front().magic_protection_pct == both.magic_protection_pct,
			      "status blob: every field ahead of the three flags keeps its offset");
		}
		// A row that sets ONLY masks_identity, so the flag cannot be riding on a neighbour's byte.
		const std::vector<status_effect_cache_row> parsed_masked =
			parse_status_effects_blob(serialize_status_effects_blob({masked}));
		check(parsed_masked.size() == 1 && parsed_masked.front().masks_identity == 1 &&
		          parsed_masked.front().disguises_factions == 0 &&
		          parsed_masked.front().inverts_movement == 0,
		      "status blob: masks_identity alone survives the round trip, and only it");

		return check.ok();
	}

	bool cache_service::self_test_spell_tooltip_projection()
	{
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;

		// --- THE SPELL ROW'S DISPLAYED ELEMENT (world.db 0112; spells.md 4.73b) ---
		//
		// Derived from the declared types rather than read off `spells.element`, which 0112 leaves stale on purpose.
		// The case that matters is Magic Missile: its column still reads 2 (once `air`, now lightning) while its
		// declaration says Magic, and a projection that read the column would put it back under Lightning.
		{
			const int elemental = static_cast<int>(game::damage_type::elemental);
			const int root = static_cast<int>(game::damage_type::none);
			const std::unordered_map<int, int> parents_0112 = {
				{static_cast<int>(game::damage_type::earth), elemental},
				{static_cast<int>(game::damage_type::lightning), elemental},
				{static_cast<int>(game::damage_type::fire), elemental},
				{static_cast<int>(game::damage_type::ice), elemental},
				{static_cast<int>(game::damage_type::magic), elemental},
				{static_cast<int>(game::damage_type::physical), root},
				{static_cast<int>(game::damage_type::melee), static_cast<int>(game::damage_type::physical)},
				{elemental, root}};
			const std::unordered_map<int, int> parents_0111 = {
				{static_cast<int>(game::damage_type::lightning), root},
				{static_cast<int>(game::damage_type::retired_electric), static_cast<int>(game::damage_type::lightning)}};
			const auto code = [](game::damage_element element) { return static_cast<std::uint16_t>(element); };
			const auto declares = [](game::damage_type type) { return std::vector<int>{static_cast<int>(type)}; };

			check(project_spell_element(parents_0112, declares(game::damage_type::fire), code(game::damage_element::fire)) ==
			          code(game::damage_element::fire),
			      "spell element: a Fire declaration displays as Fire");
			check(project_spell_element(parents_0112, declares(game::damage_type::lightning),
			                            code(game::damage_element::lightning)) == code(game::damage_element::lightning),
			      "spell element: a Lightning declaration displays as Lightning");
			check(project_spell_element(parents_0112, declares(game::damage_type::magic),
			                            code(game::damage_element::lightning)) == code(game::damage_element::magic),
			      "spell element: a Magic declaration displays as Magic (0) whatever the legacy column still says");
			check(project_spell_element(parents_0112, {}, code(game::damage_element::ice)) == code(game::damage_element::magic),
			      "spell element: a spell declaring nothing is Magic, not its legacy column");
			check(project_spell_element(parents_0112, declares(game::damage_type::melee),
			                            code(game::damage_element::lightning)) == code(game::damage_element::magic),
			      "spell element: a Physical declaration is ignored, exactly as spell_service refuses it");
			check(project_spell_element(parents_0111, declares(game::damage_type::retired_electric),
			                            code(game::damage_element::lightning)) == code(game::damage_element::lightning),
			      "spell element: below 0112 the row keeps its legacy spells.element, byte for byte");
			check(project_spell_element({}, {}, code(game::damage_element::fire)) == code(game::damage_element::fire),
			      "spell element: with no forest at all the row keeps its legacy spells.element");
		}

		// one synthetic spell_outcomes row as its cells, every column 0 unless named, so the outcomes below name
		// only the columns they mean. table_of turns rows into the set a projection reads.
		using outcome_cells = std::vector<hb::shared::db::value>;
		const row_set outcome_layout(column_list(outcome_column::names));
		const auto outcome = [&outcome_layout](int ordinal, game::outcome_kind kind,
		                                       std::initializer_list<std::pair<std::string_view, std::int64_t>> columns)
		{
			outcome_cells record(outcome_column::names.size(), static_cast<std::int64_t>(0));
			record[outcome_column::ordinal] = static_cast<std::int64_t>(ordinal);
			record[outcome_column::kind] = static_cast<std::int64_t>(static_cast<int>(kind));
			for (const auto& [name, value] : columns)
			{
				record[outcome_layout.column(name)] = value;
			}
			return record;
		};
		const auto table_of = [](const std::vector<outcome_cells>& rows)
		{
			row_set table(column_list(outcome_column::names));
			for (const outcome_cells& one : rows)
			{
				table.append(one);
			}
			return table;
		};
		const auto band = [&outcome](int ordinal, game::outcome_kind kind, int min, int max, int bonus)
		{
			return outcome(ordinal, kind,
			               {{"magnitude_min", min}, {"magnitude_max", max}, {"magnitude_bonus", bonus}});
		};
		// THE STATUS CATALOGUE'S TICK INTERVALS AS world.db AUTHORS THEM for the three statuses the shipped riders
		// land: a chill that never ticks, and a poison and a burn that tick every second.
		constexpr int chill_id = 1;
		constexpr int poison_id = 6;
		constexpr int burn_id = 7;
		constexpr int one_second_ms = 1000;
		const status_tick_lookup shipped_ticks = {{chill_id, 0}, {poison_id, one_second_ms}, {burn_id, one_second_ms}};
		const status_tick_lookup empty_catalogue;
		const auto scan_against = [&table_of](const status_tick_lookup& ticks, const std::vector<outcome_cells>& rows)
		{
			const row_set table = table_of(rows);
			std::vector<row_view> views;
			for (std::size_t at = 0; at < table.size(); ++at)
			{
				views.push_back(table[at]);
			}
			return scan_outcome_set(views, ticks);
		};
		const auto scan = [&scan_against, &shipped_ticks](const std::vector<outcome_cells>& rows)
		{ return scan_against(shipped_ticks, rows); };
		// every set of a forest in one table, its rows grouped back by set id the way load_spells groups them
		const auto project_forest = [&table_of, &shipped_ticks](const std::map<int, std::vector<outcome_cells>>& forest)
		{
			std::vector<outcome_cells> flat;
			std::vector<int> owner;
			for (const auto& [set_id, rows] : forest)
			{
				for (const outcome_cells& one : rows)
				{
					flat.push_back(one);
					owner.push_back(set_id);
				}
			}
			const row_set table = table_of(flat);
			std::map<int, std::vector<row_view>> by_set;
			for (std::size_t at = 0; at < table.size(); ++at)
			{
				by_set[owner[at]].push_back(table[at]);
			}
			return project_spell_tooltips(by_set, shipped_ticks);
		};
		const auto zero_band = [](const game::magnitude_band& quoted)
		{
			return quoted.magnitude_min == 0 && quoted.magnitude_max == 0 && quoted.magnitude_bonus == 0 &&
			       quoted.scale_stat == game::stat_code::none && quoted.scale_floor == 0 &&
			       quoted.scale_percent_per == 0.0;
		};

		// --- THE FOUR MAGNITUDE KINDS, EACH ALONE, WHICH IS THE WIDENING ITSELF ---
		//
		// Pinned one kind per case rather than as a set, because the failure being guarded against is a kind
		// silently dropping OFF the list: a single case holding all four would still pass with three of them
		// deleted, and the symptom in game is a brace token printed at the player, not a wrong number.
		check(scan({band(1, game::outcome_kind::damage, 3, 9, 0)}).magnitude.magnitude_min == 3,
		      "spell tooltip: a `damage` outcome feeds the headline band (the case that always worked)");
		const spell_tooltip_numbers healed = scan({band(1, game::outcome_kind::heal, 4, 12, 0)});
		check(healed.has_magnitude && healed.magnitude.magnitude_min == 4 && healed.magnitude.magnitude_max == 12,
		      "spell tooltip: a `heal` outcome feeds the headline band (Heal's authored 4-12)");
		const spell_tooltip_numbers restored = scan({band(1, game::outcome_kind::restore_pool, 8, 18, 0)});
		check(restored.has_magnitude && restored.magnitude.magnitude_min == 8 && restored.magnitude.magnitude_max == 18,
		      "spell tooltip: a `restore_pool` outcome feeds the headline band (Stamina Recovery's 8-18)");
		const spell_tooltip_numbers drained = scan({band(1, game::outcome_kind::drain_pool, 8, 18, 0)});
		check(drained.has_magnitude && drained.magnitude.magnitude_min == 8 && drained.magnitude.magnitude_max == 18,
		      "spell tooltip: a `drain_pool` outcome feeds the headline band (Stamina Drain's 8-18)");

		// --- THE BAND RIDES AS AUTHORED: THE BONUS APART, AND NOTHING SCALED (spells.md 4.74) ---
		//
		// THIS CHECK USED TO ASSERT THE OPPOSITE - the bonus folded into both ends - and that fold was a real fault
		// the moment a stat scaled the row. The server scales the ROLL and adds the bonus AFTER, so a band that
		// arrived with the bonus inside it could not be scaled correctly by anyone.
		const spell_tooltip_numbers bonused = scan({band(1, game::outcome_kind::damage, 3, 9, 2)});
		check(bonused.magnitude.magnitude_min == 3 && bonused.magnitude.magnitude_max == 9 &&
		          bonused.magnitude.magnitude_bonus == 2,
		      "spell tooltip: magnitude_bonus rides apart from the range and is never folded into it");
		// GREAT HEAL, AS world.db 0113 AUTHORS IT, and the figure that migration's own table promises: 12-32 scaled on
		// Spirit at 4.04545% per point is 109-291 at Spirit 200. The band is built by this projection and computed by
		// the shared function the server's roll calls, so the migration's figure, the tooltip and the roll agree.
		constexpr double spirit_heal_rate = 4.04545;
		constexpr int great_heal_min = 12;
		constexpr int great_heal_max = 32;
		constexpr int spirit_200 = 200;
		constexpr int great_heal_min_at_spirit_200 = 109;
		constexpr int great_heal_max_at_spirit_200 = 291;
		outcome_cells great_heal = outcome(
			1, game::outcome_kind::heal,
			{{"magnitude_min", great_heal_min},
			 {"magnitude_max", great_heal_max},
			 {"scale_stat", static_cast<std::int64_t>(game::stat_code::spirit)}});
		great_heal[outcome_column::scale_percent_per] = spirit_heal_rate;
		const spell_tooltip_numbers mending = scan({great_heal});
		check(mending.magnitude.scale_stat == game::stat_code::spirit && mending.magnitude.scale_floor == 0 &&
		          mending.magnitude.scale_percent_per == spirit_heal_rate,
		      "spell tooltip: the scaling columns ride through the projection exactly as authored");
		const game::magnitude_range at_spirit_200 = game::scaled_band(mending.magnitude, spirit_200);
		check(at_spirit_200.min == great_heal_min_at_spirit_200 && at_spirit_200.max == great_heal_max_at_spirit_200,
		      "spell tooltip: Great Heal at Spirit 200 reads 109-291, the figure world.db 0113's table promises");
		const game::magnitude_range at_spirit_0 = game::scaled_band(mending.magnitude, 0);
		check(at_spirit_0.min == great_heal_min && at_spirit_0.max == great_heal_max,
		      "spell tooltip: the same band at Spirit 0 reads exactly as authored, 12-32");

		// --- AND THE KINDS THAT MUST NOT FEED IT ---
		//
		// `place_field` is the one that matters. Its own magnitude columns are unread by the resolver and 0 on
		// every authored row, but a row CAN carry them, and quoting them would put a number on a field spell
		// that nothing in the game ever applies.
		const spell_tooltip_numbers status_only = scan(
			{outcome(1, game::outcome_kind::apply_status, {{"duration_ms", 8000}, {"magnitude_min", 12}})});
		check(!status_only.has_magnitude && zero_band(status_only.magnitude) && status_only.status_ms == 8000,
		      "spell tooltip: an `apply_status` magnitude is not the headline band, but its duration is read");
		const spell_tooltip_numbers placer_only = scan({band(1, game::outcome_kind::place_field, 99, 99, 0)});
		check(!placer_only.has_magnitude && zero_band(placer_only.magnitude),
		      "spell tooltip: a `place_field` row's OWN magnitude is never the headline band");

		// --- THE RIDER'S PER-TICK BAND, AND EVERY HALF OF ITS GATE (spells.md 4.74) ---
		//
		// Poison as Poison authors it - a ticking status, a magnitude, MAG-scaled - and then each way the gate must
		// close: a status that never ticks, a row with no magnitude, a status the catalogue does not hold. Last, the
		// one way it opens without the status's own interval: a row that authors its own tick_ms.
		constexpr int rider_ms = 8000;
		constexpr int venom_magnitude = 12;
		const auto rider = [&outcome](int status_id, int magnitude_max, int tick_ms)
		{
			return outcome(1, game::outcome_kind::apply_status,
			               {{"duration_ms", rider_ms},
			                {"status_effect_id", status_id},
			                {"magnitude_min", magnitude_max},
			                {"magnitude_max", magnitude_max},
			                {"tick_ms", tick_ms},
			                {"scale_stat", static_cast<std::int64_t>(game::stat_code::magic)}});
		};
		const spell_tooltip_numbers venom = scan({rider(poison_id, venom_magnitude, 0)});
		check(venom.status_ms == rider_ms && venom.status_tick.magnitude_max == venom_magnitude &&
		          venom.status_tick.scale_stat == game::stat_code::magic,
		      "spell tooltip: a ticking rider's magnitude rides as its per-tick band, scaling included");
		check(zero_band(scan({rider(chill_id, venom_magnitude, 0)}).status_tick),
		      "spell tooltip: a rider whose status never ticks quotes NO per-tick band, whatever magnitude it carries");
		check(zero_band(scan({rider(poison_id, 0, 0)}).status_tick),
		      "spell tooltip: a ticking rider with no magnitude_max quotes no per-tick band - it lands a magnitude of 0");
		check(zero_band(scan_against(empty_catalogue, {rider(poison_id, venom_magnitude, 0)}).status_tick),
		      "spell tooltip: a rider naming a status the catalogue does not hold quotes no per-tick band");
		check(scan({rider(chill_id, venom_magnitude, one_second_ms)}).status_tick.magnitude_max == venom_magnitude,
		      "spell tooltip: a row's own tick_ms makes its rider periodic over a status that does not tick");
		const game::magnitude_range venom_ticks = game::status_tick_range(venom.status_tick, 0);
		check(venom_ticks.min == game::status_tick_roll_min && venom_ticks.max == venom_magnitude,
		      "spell tooltip: an unscaled venom of 12 ticks for 1 to 12, the tick floor to the magnitude");

		// --- FIRST-WINS, BY ORDINAL, ACROSS KINDS ---
		//
		// Both directions, because a rule that only ever sees damage-then-heal would also be satisfied by
		// "damage always wins" - which is the rule that was rejected.
		const spell_tooltip_numbers heal_first =
			scan({band(1, game::outcome_kind::heal, 4, 12, 0), band(2, game::outcome_kind::damage, 30, 40, 0)});
		check(heal_first.magnitude.magnitude_min == 4 && heal_first.magnitude.magnitude_max == 12,
		      "spell tooltip: a heal at the lower ordinal wins over a damage row below it");
		const spell_tooltip_numbers damage_first =
			scan({band(1, game::outcome_kind::damage, 30, 40, 0), band(2, game::outcome_kind::heal, 4, 12, 0)});
		check(damage_first.magnitude.magnitude_min == 30 && damage_first.magnitude.magnitude_max == 40,
		      "spell tooltip: a damage row at the lower ordinal wins over a heal below it");
		// The rows handed over in DESCENDING ordinal. "First" has to mean the table's first, not the caller's,
		// or the answer would depend on the order SQLite happened to return - which no test of a sorted input
		// can see.
		const spell_tooltip_numbers unordered =
			scan({band(2, game::outcome_kind::heal, 4, 12, 0), band(1, game::outcome_kind::damage, 30, 40, 0)});
		check(unordered.magnitude.magnitude_min == 30,
		      "spell tooltip: the walk orders by `ordinal`, so the caller's row order cannot change it");

		// --- THE ONE HOP, WHICH IS THE WHOLE SECOND HALF OF THIS TEST ---
		//
		// TWO AUTHORED SHAPES AFTER world.db 0113, because the hop now carries two different things. Poison Cloud's
		// payload is NOTHING BUT its venom - the cloud is the applicator and the status is the damage - so it has a
		// rider and no band at all. Fire Wall's payload strikes AND burns. Each placing row carries a 30 s lifetime
		// and its own unread 99, and every number below is asserted against the one it could be mistaken for.
		constexpr int cloud_spell_set = 37;
		constexpr int cloud_payload_set = 43;
		constexpr int wall_spell_set = 35;
		constexpr int wall_payload_set = 41;
		constexpr int field_lifetime_ms = 30000;
		constexpr int burn_magnitude = 10;
		constexpr int wall_strike_min = 1;
		constexpr int wall_strike_max = 6;
		const auto placer = [&outcome](int payload_set)
		{
			return outcome(1, game::outcome_kind::place_field,
			               {{"duration_ms", field_lifetime_ms},
			                {"tick_ms", one_second_ms},
			                {"field_outcome_set_id", payload_set},
			                {"magnitude_min", 99},
			                {"magnitude_max", 99}});
		};
		outcome_cells wall_burn = rider(burn_id, burn_magnitude, 0);
		wall_burn[outcome_column::ordinal] = static_cast<std::int64_t>(2);
		std::map<int, std::vector<outcome_cells>> authored;
		authored[cloud_spell_set] = {placer(cloud_payload_set)};
		authored[cloud_payload_set] = {rider(poison_id, venom_magnitude, 0)};
		authored[wall_spell_set] = {placer(wall_payload_set)};
		authored[wall_payload_set] = {band(1, game::outcome_kind::damage, wall_strike_min, wall_strike_max, 0),
		                              wall_burn};
		const std::unordered_map<int, spell_tooltip_numbers> projected =
			project_forest(authored);
		const spell_tooltip_numbers& cloud = projected.at(cloud_spell_set);
		check(cloud.has_field && cloud.field_duration_ms == field_lifetime_ms,
		      "spell tooltip: the field's LIFETIME is the place_field row's own duration_ms");
		check(zero_band(cloud.field_magnitude),
		      "spell tooltip: a cloud whose payload only poisons has NO field band, so {field_damage_*} binds nothing");
		check(cloud.field_status_ms == rider_ms && cloud.field_status_tick.magnitude_max == venom_magnitude,
		      "spell tooltip: the cloud's venom travels the hop - its duration and its per-tick band both");
		check(cloud.status_ms == 0 && zero_band(cloud.status_tick),
		      "spell tooltip: the payload's venom is not the placing spell's OWN status, so {status_duration} stays "
		      "unbound on a field spell");
		check(cloud.field_duration_ms != cloud.field_status_ms,
		      "spell tooltip: the 30 s lifetime and the 8 s venom are never the same number");
		check(!cloud.has_magnitude && zero_band(cloud.magnitude),
		      "spell tooltip: a field spell's headline band stays zero, so {damage_min} binds only per-cast");
		const spell_tooltip_numbers& wall = projected.at(wall_spell_set);
		check(wall.field_magnitude.magnitude_min == wall_strike_min && wall.field_magnitude.magnitude_max == wall_strike_max,
		      "spell tooltip: a wall's field band is the PAYLOAD set's strike, not the placing row's own 99");
		check(wall.field_status_ms == rider_ms && wall.field_status_tick.magnitude_max == burn_magnitude,
		      "spell tooltip: a wall that strikes AND burns carries both - its strike band and its burn's tick band");

		// THE REFERENCE POINTS BOTH WAYS, which is what makes the two passes necessary. A payload set with a
		// HIGHER id than the set naming it is walked after it, so a single-pass projection would copy a band
		// that had not been scanned yet - and would silently answer 0. The rider rides both directions too.
		outcome_cells second_rider = rider(poison_id, venom_magnitude, 0);
		second_rider[outcome_column::ordinal] = static_cast<std::int64_t>(2);
		std::map<int, std::vector<outcome_cells>> backward;
		backward[9] = {outcome(1, game::outcome_kind::place_field,
		                       {{"duration_ms", 12000}, {"field_outcome_set_id", 2}})};
		backward[2] = {band(1, game::outcome_kind::damage, 2, 8, 0), second_rider};
		const std::unordered_map<int, spell_tooltip_numbers> resolved_backward =
			project_forest(backward);
		check(resolved_backward.at(9).field_magnitude.magnitude_min == 2 &&
		          resolved_backward.at(9).field_magnitude.magnitude_max == 8 &&
		          resolved_backward.at(9).field_status_tick.magnitude_max == venom_magnitude,
		      "spell tooltip: a payload set with a LOWER id than its placer resolves, band and rider");
		std::map<int, std::vector<outcome_cells>> forward;
		forward[2] = {outcome(1, game::outcome_kind::place_field,
		                      {{"duration_ms", 12000}, {"field_outcome_set_id", 9}})};
		forward[9] = {band(1, game::outcome_kind::damage, 2, 8, 0), second_rider};
		const std::unordered_map<int, spell_tooltip_numbers> resolved_forward =
			project_forest(forward);
		check(resolved_forward.at(2).field_magnitude.magnitude_min == 2 &&
		          resolved_forward.at(2).field_magnitude.magnitude_max == 8 &&
		          resolved_forward.at(2).field_status_tick.magnitude_max == venom_magnitude,
		      "spell tooltip: a payload set with a HIGHER id than its placer resolves (the two-pass case)");

		// A DANGLING REFERENCE. The boot validator drops such a row with a warning, so the cache must simply
		// answer nothing rather than fault - and the duration must still be honest, because the row's lifetime
		// is on the row itself and does not depend on the reference at all.
		std::map<int, std::vector<outcome_cells>> dangling;
		dangling[1] = {outcome(1, game::outcome_kind::place_field,
		                       {{"duration_ms", 5000}, {"field_outcome_set_id", 404}})};
		const std::unordered_map<int, spell_tooltip_numbers> resolved_dangling =
			project_forest(dangling);
		const spell_tooltip_numbers& orphan = resolved_dangling.at(1);
		check(zero_band(orphan.field_magnitude) && zero_band(orphan.field_status_tick) && orphan.field_status_ms == 0 &&
		          orphan.field_duration_ms == 5000,
		      "spell tooltip: a payload reference to a set that is not there yields no band and no crash");

		// --- THE LAST HOP: THE BYTES A CLIENT ACTUALLY PARSES ---
		//
		// The tail from tick_interval_ms onward was REWRITTEN on 2026-09-10 - four bands and a second rider duration -
		// so this pins every band at its real offset and asserts the row's exact byte count. The count is the number
		// the other side must parse, written down for the reason the status blob's is: on 2026-09-08 a widening that
		// landed on one side only ran the reader off the end, parse returned {}, and a catalogue went to zero rows
		// with no error anywhere. A round trip alone cannot see that, because both halves of it move together.
		//
		// EVERY BAND IS DISTINCT, so a reader that swapped two bands - or read one field of a band out of order - fails
		// the comparison instead of reading back an identical neighbour. And the rate is not a finite binary fraction,
		// so only a bit-exact encoding survives the equality below.
		const auto distinct_band = [spirit_heal_rate](int seed)
		{
			game::magnitude_band made;
			made.magnitude_min = seed;
			made.magnitude_max = seed + 1;
			made.magnitude_bonus = seed + 2;
			made.scale_stat = game::stat_code::spirit;
			made.scale_floor = seed + 3;
			made.scale_percent_per = spirit_heal_rate + seed;
			return made;
		};
		const auto same_band = [](const game::magnitude_band& a, const game::magnitude_band& b)
		{
			return a.magnitude_min == b.magnitude_min && a.magnitude_max == b.magnitude_max &&
			       a.magnitude_bonus == b.magnitude_bonus && a.scale_stat == b.scale_stat &&
			       a.scale_floor == b.scale_floor && a.scale_percent_per == b.scale_percent_per;
		};
		constexpr int headline_seed = 11;
		constexpr int status_tick_seed = 21;
		constexpr int field_seed = 31;
		constexpr int field_tick_seed = 41;
		spell_cache_row wire;
		wire.id = 37;
		wire.spell_name = "poison_cloud";
		wire.display_id = "fog_green";
		wire.tooltip_magnitude = distinct_band(headline_seed);
		wire.tooltip_status_ms = 4000;
		wire.tooltip_status_tick = distinct_band(status_tick_seed);
		wire.tooltip_field_duration_ms = field_lifetime_ms;
		wire.tooltip_field_magnitude = distinct_band(field_seed);
		wire.tooltip_field_status_ms = rider_ms;
		wire.tooltip_field_status_tick = distinct_band(field_tick_seed);
		wire.circle = 5;
		wire.tick_count = 1;
		const std::vector<std::uint8_t> blob = serialize_spells_blob({wire});
		// u16 row count, then per row: 22 u16 (id, the eight requirement/classification fields, the eleven
		// timing/geometry fields and the two status durations), two length-prefixed strings, 2 i32 (mana, learn),
		// 1 u32 (the field lifetime) and 4 bands. A band is 4 i32 (min, max, bonus, floor), a u16 and a u64.
		constexpr std::size_t row_u16_count = 22;
		constexpr std::size_t row_i32_count = 2;
		constexpr std::size_t row_band_count = 4;
		constexpr std::size_t band_i32_count = 4;
		constexpr std::size_t documented_band_bytes = 26;
		constexpr std::size_t band_bytes =
			band_i32_count * sizeof(std::int32_t) + sizeof(std::uint16_t) + sizeof(std::uint64_t);
		check(band_bytes == documented_band_bytes, "spell blob: one magnitude_band is the 26 bytes protocol.h documents");
		const std::size_t expected_bytes = sizeof(std::uint16_t) + row_u16_count * sizeof(std::uint16_t) +
		                                   row_i32_count * sizeof(std::int32_t) + sizeof(std::uint32_t) +
		                                   row_band_count * band_bytes + sizeof(std::uint16_t) + wire.spell_name.size() +
		                                   sizeof(std::uint16_t) + wire.display_id.size();
		check(blob.size() == expected_bytes,
		      "spell blob: one row is exactly the byte layout the client must parse");
		const std::vector<spell_cache_row> parsed = parse_spells_blob(blob);
		check(parsed.size() == 1, "spell blob: one row in, one row out");
		if (parsed.size() == 1)
		{
			const spell_cache_row& back = parsed.front();
			check(same_band(back.tooltip_magnitude, wire.tooltip_magnitude) &&
			          same_band(back.tooltip_status_tick, wire.tooltip_status_tick) &&
			          same_band(back.tooltip_field_magnitude, wire.tooltip_field_magnitude) &&
			          same_band(back.tooltip_field_status_tick, wire.tooltip_field_status_tick),
			      "spell blob: all four tooltip bands survive the round trip field for field, the rate bit-exact");
			check(back.tooltip_status_ms == wire.tooltip_status_ms &&
			          back.tooltip_field_duration_ms == wire.tooltip_field_duration_ms &&
			          back.tooltip_field_status_ms == wire.tooltip_field_status_ms,
			      "spell blob: the three durations between the bands keep their places");
			check(back.id == wire.id && back.spell_name == wire.spell_name && back.display_id == wire.display_id &&
			          back.circle == wire.circle && back.tick_count == wire.tick_count,
			      "spell blob: every field ahead of the tooltip bands keeps the offset it had");
		}

		return check.ok();
	}
#endif

} // namespace hb::shared::net
