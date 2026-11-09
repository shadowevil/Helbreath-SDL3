#pragma once

#include "shared/db/database.h"
#include "shared/game/affix.h"

#include <array>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace hb::shared::game
{

	// HB-0840: an affix as hb_world holds it, and the load's fault rules, shared so the world server and the login
	// server judge one row alike (a faulted affix loads nowhere and tints nothing).

	// HB-0840 #2: an affix attribute (hb_world affix_attributes): the name, kind, classes and tint every version of it
	// shares. Its name is localization affix.<internal_name>.name.
	struct affix_attribute_definition
	{
		int id = 0;
		std::string internal_name; // sharp
		int affix_kind = 0;        // game::affix_kind
		int item_classes = 0;      // game::affix_item_class bits
		int color_id = 0;          // the tint, not the effects'; 0 = none
	};

	// One affix (hb_world affixes, F.9, G.8): one version of an attribute, with a price rule over up to four dedicated
	// item_effects rows, filled from slot 1 (0 = an empty slot), as an item type's effect slots are.
	struct affix_definition
	{
		int id = 0;
		std::string internal_name; // the version's own name (sharp_v3)
		int attribute_id = 0;      // affix_attributes(id)
		int version = 0;           // affix_version_first..affix_version_max
		// the attribute's kind, classes and tint, copied in by attach_affix_attribute
		int affix_kind = 0;   // game::affix_kind
		int item_classes = 0; // game::affix_item_class bits
		// affixes.item_classes as stored (H.3.3): nullopt = NULL, the attribute's classes; else a subset of them
		std::optional<int> own_item_classes;
		// affixes.effect_id1..4: what the affix does (dedicated: no item type and no other affix names one)
		std::array<int, affix_effect_slot_count> effect_ids{};
		int color_id = 0; // the attribute's tint, not the effects'
		int price_flat = 0;
		int price_multiplier_pct = percent_whole;
		// HB-0843: affixes.unique_group_id, the uniqueness group a copy carrying it joins; 0 = none
		int unique_group_id = 0;
		// G.7: one of its effects acts where a blow lands; derived when it is served (affix_needs_hit_location)
		bool needs_hit_location = false;
	};

	// The parts of one of the affix's item_effects rows its fault rules read (F.6 on the effect row, F.9).
	struct affix_effect_row
	{
		int id = 0;      // item_effects.id, named in a fault
		int kind = 0;    // game::item_effect
		int trigger = 0; // game::effect_trigger
		int value_min = 0;
		int value_max = 0;
		int status_effect_id = 0;
		int lifetime_seconds = 0; // 0 = NULL: a poison with no expiry (G.5)
	};

	// Why the affix row itself may not load: its id, attribute id or version, an empty first effect slot, a slot set
	// after an empty one, or one effect id in two slots; empty when it may.
	[[nodiscard]] std::string affix_fault(const affix_definition& affix);
	// Why an attribute may not load: its id, an empty or all-digit name (an affix_ref of digits is an affix id), its
	// kind, classes or tint; empty when it may.
	[[nodiscard]] std::string affix_attribute_fault(const affix_attribute_definition& attribute);
	// Why the affix may not load because its own internal_name is an attribute's (an affix_ref names one or the
	// other, never both); empty when it may. `names_an_attribute` is each server's own lookup.
	[[nodiscard]] std::string affix_name_clash_fault(const affix_definition& affix, bool names_an_attribute);
	// Copies the attribute's kind, classes and tint onto the affix (the affix's own classes, when it narrows them);
	// both servers call it before the effect rules, which read the classes.
	void attach_affix_attribute(affix_definition& affix, const affix_attribute_definition& attribute);
	// H.3.3: why an affix's own item_classes may not load: not a non-empty subset of its attribute's classes; empty
	// when it may (and when it has none).
	[[nodiscard]] std::string affix_classes_fault(const affix_definition& affix,
	                                              const affix_attribute_definition& attribute);
	// Why the affix may not load over one of its effect rows: the kind no affix carries, the trigger, the classes the
	// kind acts on, or the kind's value bounds; empty when it may. The cross-catalog rules are affix_claim_fault.
	[[nodiscard]] std::string affix_effect_fault(const affix_definition& affix, const affix_effect_row& effect);
	// G.8, over all of the affix's effect rows together: two of one kind, or more than one on_attack effect.
	[[nodiscard]] std::string affix_effects_fault(const affix_definition& affix,
	                                              std::span<const affix_effect_row> effects);

	// Who else names one of the affix's effect rows (F.9), as each server finds it in its own reads.
	struct affix_effect_claims
	{
		bool slotted_by_item = false; // an items.effect_id1..4 names it
		int owner_affix_id = 0;       // the lowest affix id naming it (this one when alone)
	};
	// Why the affix may not load because effect `effect_id` is not its own: an item type slots it, or a lower affix id
	// names it too; empty when the row is the affix's alone.
	[[nodiscard]] std::string affix_claim_fault(const affix_definition& affix, int effect_id,
	                                            const affix_effect_claims& claims);

	// One set effect slot of an affix as a server resolved it: the row (nullopt = not loaded) and who else names it.
	struct affix_effect_view
	{
		int effect_id = 0;
		std::optional<affix_effect_row> row;
		affix_effect_claims claims;
	};
	// Every rule over an affix's effect rows, the one call both servers make: each set slot (in slot order) loaded,
	// its own and of an affix kind (affix_claim_fault, affix_effect_fault), then affix_effects_fault over them all.
	// Empty when the affix may load.
	[[nodiscard]] std::string affix_serving_fault(const affix_definition& affix,
	                                              std::span<const affix_effect_view> effects);
	// G.7: whether any loaded row of an affix acts where a blow lands (effect_needs_hit_location).
	[[nodiscard]] bool affix_needs_hit_location(std::span<const affix_effect_view> effects);
	// The one admission rule, for store rolls, /createitem and the login doll: the class bits admit the item, and an
	// affix that needs a hit location (G.7) goes only on a piece that guards an armour location.
	[[nodiscard]] bool affix_admits_piece(const affix_definition& affix, affix_item_class item_class,
	                                      bool armor_located);

	// The one reading of hb_world affixes and affix_attributes rows, for both servers: the columns a select must
	// name, and the row to a definition (a NULL integer reads 0). An affix row carries no kind, classes or tint until
	// attach_affix_attribute.
	[[nodiscard]] std::vector<std::string> affix_row_columns();
	[[nodiscard]] affix_definition read_affix_row(const hb::shared::db::row_set& rows,
	                                              const hb::shared::db::row_set::row_view& row);
	[[nodiscard]] std::vector<std::string> affix_attribute_columns();
	[[nodiscard]] affix_attribute_definition read_affix_attribute_row(const hb::shared::db::row_set& rows,
	                                                                  const hb::shared::db::row_set::row_view& row);
	// The affixes columns of the effect slots, in slot order.
	inline constexpr std::array<std::string_view, affix_effect_slot_count> affix_effect_slot_columns = {
		"effect_id1", "effect_id2", "effect_id3", "effect_id4"};

} // namespace hb::shared::game
