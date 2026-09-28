#pragma once

#include "renderer.h"

#include <cstdint>
#include <span>
#include <string>

namespace hb::client
{

	struct screen_context;

	// One owned item to draw free-floating on the panel: which display to render (display_id) and where on the
	// panel (pos_x/pos_y, panel-relative logical pixels, pos_z the draw layer), plus the stack size and the
	// localized text its tooltip shows. Populated from the inventory_update stream; the display_id resolves to a
	// pack icon, or a magenta placeholder when the catalog cannot resolve it. guid is the durable instance id a
	// drag persists against.
	struct panel_item
	{
		std::uint64_t guid = 0;
		std::uint16_t display_id = 0;
		int location = 0;     // item_location enum: 0 inventory (bag), 1 equipped, 2 storage
		int pos_x = 0;
		int pos_y = 0;
		int pos_z = 1;        // draw layer / stacking order (higher = nearer the front)
		int quantity = 1;
		// gameplay stats the tooltip shows (enum codes from shared/game/item.h; the client localizes them)
		std::uint16_t item_type = 0;
		std::uint16_t item_sub_type = 0;
		int material_type = 0;
		int equip_position = 0;
		// use-effect (item_effect enum + its two values): effect_id 0 = none; value1/value2 feed the {v1}/{v2} of the
		// server's localized template (a future cache deliverable). The double-click-to-use gate is server-validated.
		int effect_id = 0;
		int effect_type = 0; // effect_trigger enum (0 = none, on_use = 1): the tooltip's "On use:" / "On hit:" prefix
		int effect_value1 = 0;
		int effect_value2 = 0;
		// melee damage range for a weapon (0/0 for non-weapons); the tooltip shows "Damage: min-max"
		int damage_min = 0;
		int damage_max = 0;
		int defense = 0; // defense for an armor/clothing item (0 otherwise); the tooltip shows "Defense: N"
		int sex_restriction = 0; // sex_requirement enum (0 = any); gates equip + shows a "<sex> only" tooltip line
		// the gameplay definition id (world.db items(id), from the items cache / the wire) - keys cache lookups
		// (the gold wallet sum); 0 = unknown (a cache-miss placeholder)
		int item_id = 0;
		// per-instance durability (.claude/design/plans/completed/shop-dialog.md, phase 2a). 0/0 = indestructible (no read-out);
		// 0 of a positive max = BROKEN: the icon reads red, equip/use is blocked up front, repair restores it.
		int current_durability = 0;
		int max_durability = 0;
		// what a shop pays for ONE unit (items cache sell_price; 0 = not sellable). Carried on the item so the
		// shop's sell/repair read-outs price from the same number the server charges with.
		int sell_price = 0;
		std::string name;        // tooltip title (raw internal item name)
		std::string description; // tooltip body (raw interim placeholder)
		// the effect's raw INTERNAL name from the wire (e.g. "heal"; empty = no effect). The tooltip shows this raw,
		// like the name/description - the localized effect DESCRIPTION is server-authored and comes from the cache.
		std::string effect_name;
	};

	// The shared holder for the item TOOLTIP renderers. The draggable inventory WINDOW this once was has been
	// superseded by inventory_dialog; only the two static tooltip entry points remain, so every window (the
	// inventory dialog, the Character sheet, the shop) draws one consistent item tooltip.
	class inventory_panel
	{
	public:
		// Draws the standard item tooltip (name / type / material / equip slot / description) near the cursor, in
		// UI-logical space clamped to the view. Static so any window can reuse the one tooltip look - the Character
		// window shows it for the equip slot under the cursor. Pass the item whose tooltip to show.
		static void render_item_tooltip(renderer& target, screen_context& ctx, const panel_item& item);

		// Draws the held-item tooltip: the tooltip for the item with `held_guid` in `items`, or nothing when
		// held_guid is 0 / not present. The shared "what is on the cursor" tooltip every drag SOURCE shows.
		static void render_held_tooltip(renderer& target, screen_context& ctx, std::span<const panel_item> items,
		                                std::uint64_t held_guid);

	private:
		// Draws the held item's tooltip - a minimal rounded strip (90% backing + 1px border, no panel chrome) - at
		// the cursor, clamped to the UI view. The manager draws this pass inside the owning window's UI scale about
		// the cursor, so the tooltip matches the window it came from. The layout, top to bottom: the white name; a
		// stats row with the type-subtype on the left and the material on the right; the equip slot; a thin divider;
		// then the smaller, greyed description. Empty fields are skipped. Shared by both entry points above.
		static void draw_item_tooltip(renderer& target, screen_context& ctx, const panel_item& item);
	};

} // namespace hb::client
