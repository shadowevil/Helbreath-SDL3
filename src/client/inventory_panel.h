#pragma once

#include "item_text.h" // effect_slots
#include "renderer.h"

#include <cstdint>
#include <span>
#include <string>

namespace hb::client
{

	class font;
	struct screen_context;

	// One owned item from the inventory_update stream: its icon (display_id; magenta placeholder when unresolved),
	// panel-relative position and layer, and what its tooltip shows. guid is the durable id a drag persists against.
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
		int equip_position = 0; // the ITEM's position (a ring is finger)
		int worn_slot = 0;      // while equipped, the slot it occupies (a ring: right_finger / left_finger); 0 otherwise
		// the effect slots (item_effects ids, 0 = empty; HB-0388): one tooltip line each, resolved through the cache
		item_text::effect_slots effect_ids{};
		// melee damage range for a weapon (0/0 for non-weapons); the tooltip shows "Damage: min-max"
		int damage_min = 0;
		int damage_max = 0;
		int defense = 0; // defense for an armor/clothing item (0 otherwise); the tooltip shows "Defense: N"
		int sex_restriction = 0; // sex_requirement enum (0 = any); gates equip + shows a "<sex> only" tooltip line
		int faction_restriction = 0; // game::faction (0 = any); gates equip + shows a "<faction> only" tooltip line
		// the gameplay definition id (items cache / the wire) that keys cache lookups; 0 = unknown (a cache miss)
		int item_id = 0;
		// HB-0475: the tint a worn piece came with on the wire (another player's); 0 = take it from item_id's row
		std::uint16_t color_id = 0;
		// per-instance durability (plans/completed/shop-dialog.md 2a): 0/0 = indestructible, 0 of a positive max = broken
		int current_durability = 0;
		int max_durability = 0;
		// what a shop pays for ONE unit (0 = not sellable): the same number the server charges with
		int sell_price = 0;
		std::string name;        // tooltip title (raw internal item name)
		std::string description; // tooltip body (raw interim placeholder)
	};

	// The one item tooltip every window (inventory, Character sheet, shop) draws; the inventory window itself is
	// inventory_dialog now.
	class inventory_panel
	{
	public:
		// the item's tooltip at the cursor, clamped to the view: name, stat rows, a divider, the description and
		// the stack size, skipping empty rows. Drawn inside the owning window's UI scale about the cursor.
		static void render_item_tooltip(renderer& target, screen_context& ctx, const panel_item& item);

		// the tooltip of the item with held_guid (what is on the cursor); nothing for 0 or a guid not in items
		static void render_held_tooltip(renderer& target, screen_context& ctx, std::span<const panel_item> items,
		                                std::uint64_t held_guid);

	private:
		// one tooltip effect line, and whether it takes something away (drawn red rather than green)
		struct effect_row
		{
			std::string text;
			bool penalty = false;
		};

		// one left-aligned stat row at (text_x, y); advances y by the row height
		static void draw_stat_line(renderer& target, font& stat_font, const std::string& text, int text_x, int& y,
		                           int stat_h, const color& text_color);
		// the same for a row authored in lang.json, read as markup; server content keeps draw_stat_line (plain)
		static void draw_template_line(renderer& target, font& stat_font, const std::string& text, int text_x, int& y,
		                               int stat_h, const color& text_color);

		static constexpr int divider_thickness = 1; // the rule between the stats and the description
	};

} // namespace hb::client
