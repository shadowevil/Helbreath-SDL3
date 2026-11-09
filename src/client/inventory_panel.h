#pragma once

#include "item_text.h" // effect_slots
#include "renderer.h"
#include "rich_text.h"     // the tooltip rows are laid-out rich text
#include "tooltip_style.h" // item_fonts

#include "shared/game/item_requirements.h" // item_requirements: the Requires rows and the equip pre-check

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace hb::shared::net
{
	struct item_affix_block;
	struct item_cache_row;
}

namespace hb::client
{

	class font;
	struct screen_context;

	// One owned item from the inventory_update stream: its icon (display_id; magenta placeholder when unresolved),
	// panel-relative position and layer, and what its tooltip shows. row_id is the durable id a drag persists against.
	struct panel_item
	{
		std::uint64_t row_id = 0;
		// HB-0898: a whole copy's identity (item_provenance.uiid), constant across every row it moves through; 0 = a stack
		std::uint32_t uiid = 0;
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
		// HB-0840 G.6: the weapon's 1999 dice count; an affix's dice sides raise the max once per die
		int damage_dice = hb::shared::game::single_damage_die;
		int defense = 0; // defense for an armor/clothing item (0 otherwise); the tooltip shows "Defense: N"
		int block_chance = 0; // a shield's block % at full Shield skill (0 otherwise); the tooltip shows "Block chance: N%"
		int sex_restriction = 0; // sex_requirement enum (0 = any); gates equip + shows a "<sex> only" tooltip line
		int faction_restriction = 0; // game::faction (0 = any); gates equip + shows a "<faction> only" tooltip line
		// the gameplay definition id (items cache / the wire) that keys cache lookups; 0 = unknown (a cache miss)
		int item_id = 0;
		// HB-0475 / HB-0597: this copy's tint off the wire (a worn piece, or a dyed bag item); 0 = item_id's row
		std::uint16_t color_id = 0;
		// HB-0858: a REMOTE player's worn piece glow off the wire (game::item_glow); the own gear reads the items cache
		std::uint8_t glow = 0;
		// HB-0840: this copy's affix (affixes cache id; 0 = none). Its name, tint and tooltip line resolve from the
		// cache at draw time (item_text::instance_name, item_art::color_of_copy), so a late cache corrects itself.
		int affix_id = 0;
		// HB-0840: the server's after-tax value of ONE of this copy (an affixed copy only; 0 = use sell_price)
		int unit_value = 0;
		// per-instance durability (plans/completed/shop-dialog.md 2a): 0/0 = indestructible, 0 of a positive max = broken
		int current_durability = 0;
		int max_durability = 0;
		// what a shop pays for ONE unit (0 = not sellable): the same number the server charges with
		int sell_price = 0;
		// HB-0521: false = no shop buys it (sell_price still quotes repairs)
		bool sellable = true;
		// HB-0588: the open shop's exact gold per unit (0 = that shop refuses it); empty = no shop open, no price line
		std::optional<int> shop_offer;
		// HB-0588: a shop ware's or buy-back row's gold price as one total (the player pays it); empty = not a ware
		std::optional<int> shop_buy_price;
		// the mastery wielding it trains (masteries.id; HB-0493), shown as the tooltip's Mastery row; -1 = none
		int mastery_id = -1;
		int profession_id = 0; // the profession a gathering tool serves (professions.id), shown as the Tool row; 0 = none
		// HB-0502: how many may be worn (0 = no limit), at most one held, and game::item_bind
		int unique_equipped_limit = 0;
		bool is_unique = false;
		int bind_type = 0;
		bool is_soulbound = false; // this instance was bound by its first equip (a soulbound_on_equip item)
		bool is_dyable = false;    // HB-0597: a Dye may recolour this item (items.is_dyable)
		// HB-0775: items.required_* (0 = none) and whether it swings as a melee weapon; gates equip, shows Requires
		hb::shared::game::item_requirements requirements{};
		std::string name;       // tooltip title (raw internal item name)
		std::string description; // tooltip body (raw interim placeholder)

		// HB-0840: the value a repair quote prices this copy at: the copy's own unit_value when the server sent one
		// (an affixed copy), else the type's sell_price. Never a tax computed here.
		// 0 of a positive max is broken (0/0 is indestructible); a broken piece gives nothing (the server's rule too)
		[[nodiscard]] bool is_broken() const
		{
			return max_durability > 0 && current_durability == 0;
		}
		[[nodiscard]] int repair_value() const
		{
			return affix_id != 0 && unit_value > 0 ? unit_value : sell_price;
		}
		// HB-0840: takes the copy's affix off its wire row (bag, worn, storage, mail, buy-back); every builder of a
		// panel_item from a wire row calls it, so none forgets a field
		void apply_affix_block(const hb::shared::net::item_affix_block& affix, std::int32_t copy_unit_value);
	};

	// HB-0840: `kind` summed over the worn copies in `worn`, each copy's type slots and affix
	// (item_text::copy_effect_value), a broken piece skipped (the server's combat profile reads no broken gear); 0
	// with none. Agile's haste, the flat damage bonus and the dice sides read it.
	[[nodiscard]] int worn_effect_total(const content_cache& content, std::span<const panel_item> worn,
	                                    hb::shared::game::item_effect kind);

	// The one item tooltip every window (inventory, Character sheet, shop) draws; the inventory window itself is
	// inventory_dialog now.
	class inventory_panel
	{
	public:
		// The item's tooltip near the cursor, clamped to the view (layout B, HB-0493): a header band, the stats grid,
		// requirements, effects, the set block, the footer and last the description, skipping empty sections. Drawn
		// inside `tip`, the UI scale about the cursor; `held` clears the held sprite as well as the cursor art.
		// `avoid` (LOGICAL screen space, optional): a region the box must not cover (a window's footer buttons); the
		// box moves above it, else beside it.
		static void render_item_tooltip(renderer& target, screen_context& ctx, const tooltip_style::scope& tip,
		                                const panel_item& item, bool held = false, const rect* avoid = nullptr);

		// the tooltip of the item with held_row_id (what is on the cursor); nothing for 0 or a row_id not in items
		static void render_held_tooltip(renderer& target, screen_context& ctx, const tooltip_style::scope& tip,
		                                std::span<const panel_item> items, std::uint64_t held_row_id);

	private:
		// what one row of the tooltip is, which decides its faces, its spacing and how it is drawn
		enum class row_kind : std::uint8_t
		{
			name,        // the band's bold name
			sub,         // the band's "<sub-type> . <slot>"
			currency,    // a currency's single band row: name left, amount right
			grid,        // label left, value right
			line,        // one full-width line (a requirement, an effect, a set header or step)
			piece,       // a set piece, indented, ticked when worn
			rule,        // a thin divider
			footer,      // material left, price right, under a rule
			description, // the closing italic paragraph, wrapped
		};

		// one row as built from the item: its markup and inks (compared frame to frame, so the layout is redone only
		// when something it shows has changed)
		struct row_spec
		{
			row_kind kind = row_kind::line;
			std::string left;
			std::string right;
			color left_ink{};
			color right_ink{};
			bool ticked = false;

			[[nodiscard]] bool operator==(const row_spec&) const = default;
		};

		// one row laid out: its two measured blocks and its top within the box
		struct laid_row
		{
			rich_text::block left;
			rich_text::block right;
			int top = 0;
		};

		// everything a tooltip's rows are built from: while it holds, the rows and their layout are reused as-is
		struct tooltip_key
		{
			std::uint64_t row_id = 0;
			std::uint32_t uiid = 0;
			int item_id = 0;
			int affix_id = 0;          // HB-0840: the composed name, its line and the damage row
			std::uint16_t color_id = 0; // the dye: the name's ink follows it
			int current_durability = 0;
			int quantity = 0;
			bool is_soulbound = false; // an on-equip item's first equip rewrites its binding line
			const font* stat_face = nullptr; // the face (and so the UI scale) it was measured with
			int wearer_sex = 0;
			int wearer_faction = 0;
			bool wearer_gm_mode = false;
			int wearer_intelligence = 0;
			int wearer_spirit = 0;
			int wearer_level = 0;
			// HB-0775: the wearer's full stats the Requires rows judge (unknown_wearer_stat with no character)
			int full_level = 0;
			int full_strength = 0;
			int full_vitality = 0;
			int full_dexterity = 0;
			int full_intelligence = 0;
			int full_magic = 0;
			int full_spirit = 0;
			int full_agility = 0;
			int wearer_full_swing_slowest_pct = 0;
			int weapon_poison_tick_ms = 0; // HB-0840: a poison line names the tick
			bool wearer_int_gate_waived = false;
			// the worn set (set bonuses) folded to one value so building the key never allocates; a collision would
			// only reuse a stale tooltip until the next change
			std::uint64_t worn_items_hash = 0;
			int mastery_pct = 0;
			bool recipe_known = false; // HB-0834: a recipe note whose recipe is already in the book
			std::uint64_t content_generation = 0; // the item, effect, set and mastery caches and their strings

			[[nodiscard]] bool operator==(const tooltip_key&) const = default;
		};

		// the last tooltip laid out, kept while its key holds (ui-kit.md sect. 14: measure once, draw many)
		struct tooltip_layout
		{
			tooltip_key key;
			std::vector<row_spec> specs;
			std::vector<laid_row> rows;
			int width = 0;
			int height = 0;
			int band_height = 0;
		};

		// FNV-1a style, one 32-bit id per step (not per byte): the tooltip key's stand-in for the worn list
		static constexpr std::uint64_t fnv_offset_basis = 14695981039346656037ull;
		static constexpr std::uint64_t fnv_prime = 1099511628211ull;
		[[nodiscard]] static std::uint64_t worn_items_hash(std::span<const int> worn_item_ids);

		// the key the item's tooltip is built from this frame
		[[nodiscard]] static tooltip_key key_of(screen_context& ctx, const panel_item& item, const font& stat_face);
		// the rows the item shows, top to bottom (layout B's order)
		static std::vector<row_spec> build_rows(screen_context& ctx, const panel_item& item);
		// the stats grid, requirements and effects sections of build_rows
		// the binding and uniqueness lines, on every layout the item has (HB-0502, HB-0511)
		static void add_binding_rows(std::vector<row_spec>& rows, screen_context& ctx, const panel_item& item);
		static void add_stat_rows(std::vector<row_spec>& rows, screen_context& ctx, const panel_item& item);
		static void add_requirement_rows(std::vector<row_spec>& rows, screen_context& ctx, const panel_item& item);
		// HB-0775: the "Requires" line and one label / value row per level or stat requirement, red while unmet
		static void add_stat_requirement_rows(std::vector<row_spec>& lines, screen_context& ctx, const panel_item& item);
		static void add_effect_rows(std::vector<row_spec>& rows, screen_context& ctx, const panel_item& item);
		// HB-0840: the copy's affix lines (one per affix effect, G.8), after the type's effects, read in the same
		// `context` as them; `opens_section` = no effect line came before them
		static void add_affix_rows(std::vector<row_spec>& rows, screen_context& ctx, const panel_item& item,
		                           const item_text::effect_context& context, bool opens_section);
		// HB-0834: true when the item is a recipe note whose recipe the local player already knows
		[[nodiscard]] static bool teaches_known_recipe(screen_context& ctx, const panel_item& item);
		static void add_cast_gate_rows(std::vector<row_spec>& rows, screen_context& ctx,
		                               const hb::shared::net::item_effect_cache_row& effect);
		static void add_set_rows(std::vector<row_spec>& rows, screen_context& ctx, const panel_item& item);
		// measures every row and stacks them; fills `layout` from `specs`
		static void lay_out(tooltip_layout& layout, const tooltip_style::item_fonts& faces);
		// draws the laid-out tooltip with its top-left at (box_x, box_y)
		static void draw_layout(renderer& target, const tooltip_layout& layout, const tooltip_style::item_fonts& faces,
		                        int box_x, int box_y);
		// the faces a row's two blocks measure and draw with
		[[nodiscard]] static rich_text::faces faces_of(row_kind kind, const tooltip_style::item_fonts& faces);
		// a laid-out block's widest row, and the worn-piece tick's width
		// the footer's price column: a ware's buy price, else the open shop's sell offer, else nothing (HB-0588)
		[[nodiscard]] static std::string footer_price_of(const panel_item& item);
		[[nodiscard]] static int block_width(const rich_text::block& block);
		[[nodiscard]] static int tick_width(const tooltip_style::item_fonts& faces);

	};

} // namespace hb::client
