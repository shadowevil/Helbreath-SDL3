#pragma once

#include "renderer.h" // color: the name inks

#include "shared/game/item.h" // item_effect_slot_count
#include "shared/game/loc_reference.h" // argument_kind: typed_argument_name
#include "shared/util/claude_testing.h"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{
	class content_cache;
}

namespace hb::client::appearance
{
	struct item_color;
}

namespace hb::shared::net
{
	struct item_effect_cache_row;
	struct affix_cache_row;
	struct item_cache_row;
	struct unique_group_cache_row;
}

namespace hb::client::item_text
{

	// an item's effect slots as the items cache carries them (item_effects ids, 0 = empty)
	using effect_slots = std::array<std::uint16_t, hb::shared::game::item_effect_slot_count>;

	// The player-facing item name every surface draws (tooltip, bag, sheet, shop, ground label, prompts): the cached
	// 'item.<name>.name', raw until delivered.
	// The name is the cached one alone; any mana save is part of the authored name (HB-0615).
	[[nodiscard]] std::string display_name(const content_cache& content, std::string_view internal_name);

	// HB-0840: the name of one item COPY: display_name joined with its affix's cached 'affix.<name>.name' (raw
	// internal name until delivered) through lang.json item.name.with_prefix / with_suffix. Affix 0, or one the
	// affixes cache does not (yet) hold, gives the bare display_name. Plain text, never markup. Every surface that
	// names a copy (not a type) calls this. Memoised per (affix, item) until loc_item / affixes / loc_affix change, so
	// a per-frame call costs a lookup; the reference holds until the next call that finds the memo stale.
	[[nodiscard]] const std::string& instance_name(const content_cache& content, std::string_view internal_name,
	                                               int affix_id);

	// HB-0840 G.10 / decision #2: an affix's player-facing name, one per attribute (every version reads the cached
	// 'affix.<attribute internal_name>.name'); the attribute's raw internal name until delivered, the version's
	// when the attribute is not cached. Plain text.
	[[nodiscard]] std::string affix_name(const content_cache& content, const hb::shared::net::affix_cache_row& affix);

	// HB-0840/HB-0849: the ink an AFFIXED copy's name draws in, beside instance_name: a pale version of the copy's
	// resolved tint (appearance::swatch_of, then pale_toward_white (ui_math.h) by ui_colors::item_name_pale_factor),
	// memoised per palette entry until the palette changes; `plain` when untinted or affix_id is 0 (dyed or
	// type-coloured alone keeps the normal ink).
	[[nodiscard]] color name_ink(const appearance::item_color& tint, int affix_id, const color& plain);
	// the same pale ink, or empty when unaffixed or untinted: for a name set inside a line whose own ink it otherwise
	// keeps (a feed line, a prompt; rich_text argument inks, status_feed::push_inked)
	[[nodiscard]] std::optional<color> tint_name_ink(const appearance::item_color& tint, int affix_id);
	// the same for a copy known by its parts: the tint item_art::color_of_copy resolves (dye > affix > type)
	[[nodiscard]] std::optional<color> copy_tint_name_ink(const content_cache& content, int item_id,
	                                                      std::uint16_t dye_id, int affix_id);
	[[nodiscard]] color copy_name_ink(const content_cache& content, int item_id, std::uint16_t dye_id, int affix_id,
	                                  const color& plain);

	// HB-0840: what an effect line reads beyond its own row: the item it sits on (a {location}, a
	// {max_damage_gain}; null = unknown) and the world's poison tick (world_rules; 0 = not sent, the phrase is
	// left out)
	struct effect_context
	{
		const hb::shared::net::item_cache_row* piece = nullptr;
		int poison_tick_ms = 0;
	};

	// HB-0840: the affix's tooltip lines, one per effect slot (G.8: Ancient has two), each its effect row's own
	// effect_markup (F.9: the same path and trigger lead as a type's effects). Uncached or empty slots give no line.
	[[nodiscard]] std::vector<std::string> affix_lines(const content_cache& content,
	                                                   const hb::shared::net::affix_cache_row& affix,
	                                                   const effect_context& context = {});
	// the value_min of the affix's effect of `kind` (a game::item_effect), every slot read; 0 when it has none
	[[nodiscard]] int affix_value_of(const content_cache& content, int affix_id, hb::shared::game::item_effect kind);
	// HB-0840: `kind` summed over a copy's effects as the server reads them (item_service::copy_effects): its type's
	// own slots, then its affix's
	[[nodiscard]] int copy_effect_value(const content_cache& content, const effect_slots& type_effect_ids, int affix_id,
	                                    hb::shared::game::item_effect kind);

	// The summed on_cast mana save percent of one item's effect slots (HB-0388); 0 when it has none.
	[[nodiscard]] int mana_save_pct(const content_cache& content, const effect_slots& effect_ids);

	// Whether an effect kind takes something away from its wearer, so its tooltip line draws in the bad red rather
	// than the effect green (user ruling, HB-0388); a later penalty kind joins the list here.
	[[nodiscard]] bool effect_is_penalty(int kind);

	// The tooltip's lines below are rich-text MARKUP (rich_text all_syntax): lang.json shapes them, server content
	// inside them is escaped, and every number filled from data is bold (HB-0493). Each returns "" to omit its line.

	// "Use: Restores **15** - **25** health." - the client's trigger label, then the server's
	// 'effect.<kind>.description' with {value_min}/{value_max} filled bold (the raw kind key until delivered);
	// {spell} / {gameobject} name their row, and HB-0840's {chance} (proc_chance as a percent, up to two
	// decimals), {seconds} (lifetime_seconds) and {status} (the status's loc_status name; the raw token while that
	// status is not cached) fill from the effect row. HB-0840 G's client phrases: {inflicts} ("inflicts" at
	// proc_chance 1, else the chance), {duration} ("for N seconds", "until resisted" with no lifetime) and
	// {location} (the hit location the context's piece guards, every location for a full-body suit, none for a
	// piece with no location, "on this piece" with no piece), {max_damage_gain} (decision #4: sides x the piece's
	// damage_dice, per die with no piece) and {tick_interval} ("every N seconds" from the poison tick)
	// HB-0857: a wait in the player's words - minutes over 90 s, seconds under; the ability tooltip and feed share it
	[[nodiscard]] std::string ability_time_text(double seconds);

	[[nodiscard]] std::string effect_markup(const content_cache& content,
	                                        const hb::shared::net::item_effect_cache_row& effect,
	                                        const effect_context& context = {});
	// the same description with every placeholder filled, without its trigger lead
	[[nodiscard]] std::string effect_body(const content_cache& content,
	                                      const hb::shared::net::item_effect_cache_row& effect,
	                                      const effect_context& context = {});

	// HB-0597: a dye's colour line, "Colour: <swatch>" with the swatch drawn in the colour it dyes (an
	// appearance_colors id of usage item); 0 = the line saying it restores an item's own colour
	[[nodiscard]] std::string dye_color_markup(int color_id);

	// the header's second line (markup): "<sub-type> - <slot>", or whichever of the two the item has; a stack of
	// more than one shows "Stack of **N**" in the slot's place (stackables have no slot)
	[[nodiscard]] std::string sub_line(int item_sub_type, int equip_position, int quantity);

	// the stats grid's values; "" when the item has none
	[[nodiscard]] std::string damage_value(int damage_min, int damage_max);
	[[nodiscard]] std::string defense_value(int defense);
	// a shield's block chance at full skill, "N%"; empty for 0 (HB-0770)
	[[nodiscard]] std::string block_chance_value(int block_chance);
	[[nodiscard]] std::string durability_value(int current_durability, int max_durability);
	// "Axe **40%**" - the mastery's roster name and the character's percent in it
	[[nodiscard]] std::string mastery_value(std::string_view mastery_name, int percent);
	// a gathering tool's profession (markup, name escaped, raw until delivered); "" when the item is no tool
	[[nodiscard]] std::string tool_value(const content_cache& content, int profession_id);

	// HB-0775 the Requires rows' values: "**40**", and a melee weapon's STR "**52** (104)", its equip minimum then
	// its full swing, the full-swing figure in `full_swing_ink` (dimmed while the wearer's swing is slow; null =
	// the row's own ink). A minimum equal to the full swing shows the one figure.
	[[nodiscard]] std::string requirement_value(int required);
	[[nodiscard]] std::string full_swing_strength_value(int equip_minimum, int full_swing, const color* full_swing_ink);

	// the footer: the material on the left, "**30** gold each" / "Not sold" on the right
	[[nodiscard]] std::string footer_material(int material_type);
	[[nodiscard]] std::string footer_price(int unit_offer, int quantity);

	// a currency stack's one line: its amount, bold
	[[nodiscard]] std::string currency_amount(int quantity);
	// a mastery's localized name by roster id ('mastery.<internal_name>.name', raw until delivered); "" for an id
	// the roster does not hold
	[[nodiscard]] std::string mastery_name(const content_cache& content, int mastery_id);

	// HB-0502, plain text, "" to omit: "Soulbound" (on pickup, or an on-equip item already bound) / "Soulbound on
	// Equip" / "Account Bound"; uniqueness lines are unique_lines below
	[[nodiscard]] std::string bind_line(int bind_type, bool is_soulbound);
	// True when the instance may not leave the character (dropped, traded): mirrors the server's refusal (HB-0511).
	[[nodiscard]] bool is_bound(int bind_type, bool is_soulbound);
	// HB-0843: a uniqueness group's display name: the cached 'item.unique_group.<name>.name', else the raw internal name
	[[nodiscard]] std::string unique_group_name(const content_cache& content,
	                                            const hb::shared::net::unique_group_cache_row& group);
	// HB-0902: the player-facing name of one typed chat-reply argument (loc_reference.h), plain text. Each kind reads its
	// own cached name (item, unique group, spell, creature, map, affix) and falls back to the raw internal value.
	[[nodiscard]] std::string typed_argument_name(const content_cache& content, hb::shared::game::loc_reference::argument_kind kind,
	                                              std::string_view value);
	// HB-0843: one plain line per group the copy reaches (type, type effects, affix, affix effects; once each):
	// "Unique: <group> (N owned)" / "Unique - Equipped: <group> (N worn)"; empty when it reaches none
	[[nodiscard]] std::vector<std::string> unique_lines(const content_cache& content, int type_group_id,
	                                                    const effect_slots& type_effect_ids, int affix_id);
	// HB-0874: true when an effect fires on activation (the "On activate" lead); only one such item may be worn
	[[nodiscard]] bool has_activated_ability(const content_cache& content, const effect_slots& effect_ids);
	// "Unique - Equipped: Special Ability (1)"
	[[nodiscard]] std::string unique_ability_line();

	// a currency stack on the ground, plain text: "1,250 Gold" (HB-0497)
	[[nodiscard]] std::string currency_label(std::string_view name, int quantity);

	// lang.json names for the item enum codes (shared/game/item.h) as the wire sends them. Every function here
	// returns "" for a line the tooltip should omit (an unknown or "none" code, an absent value).
	[[nodiscard]] std::string type_name(int item_type);
	[[nodiscard]] std::string sub_type_name(int item_sub_type);
	[[nodiscard]] std::string material_name(int material_type);
	[[nodiscard]] std::string equip_position_name(int equip_position);

	// thousands separators: 100000 -> "100,000"
	[[nodiscard]] std::string grouped_number(std::int64_t value);

	// "Female only" / "Male only"; empty for an unrestricted item (plain text)
	[[nodiscard]] std::string sex_restriction_line(int sex_restriction);

	// "Aresden only" / "Elvine only"; empty for an item every faction may use (HB-0463; plain text)
	[[nodiscard]] std::string faction_restriction_line(int faction_restriction);

	// one member piece of a set: its display name (plain text) and whether the character wears it
	struct set_piece
	{
		std::string name;
		bool worn = false;
	};

	// one "(n) Set: ..." step (markup), lit once that many pieces are worn
	struct set_step
	{
		std::string text;
		bool active = false;
	};

	// one set the item belongs to (HB-0465): the header (markup), every member piece, then its bonus steps
	struct set_block
	{
		std::string header;
		std::vector<set_piece> pieces;
		std::vector<set_step> steps;
	};

	[[nodiscard]] std::vector<set_block> set_blocks(const content_cache& content, int item_id,
	                                                std::span<const int> worn_item_ids);

#ifdef DEF_CLAUDE_TESTING
	// HB-0840: the affix checks over a cache built in memory: name composition, the name ink and its pale shift,
	// color_of_copy's precedence (weapons only), the affix lines with Poisonous's {inflicts} / {duration} /
	// {status}, Ancient's two lines, the dice range, Absorption's {location}, the 37-byte inventory row and the
	// 20-byte effect row. Each check logs its own ok / FAIL line; false on any failure.
	bool affix_self_test();
#endif

} // namespace hb::client::item_text
