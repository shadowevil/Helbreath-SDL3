#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string_view>
#include <utility>

namespace hb::shared::game
{

	// The single source of truth for the item enum CODES stored in the databases, shared by client and server.
	// Values are STABLE - never renumber one; append new ones.

	// The slot an item equips to, numbered as the 1999 equip positions and the client paper-doll anchors; 0 = not worn.
	enum class equip_position : std::uint8_t
	{
		none = 0,
		head = 1,
		body = 2,
		under_armor = 3, // worn under the body piece (hauberks, shirts)
		pants = 4,
		feet = 5,        // shoes, boots
		neck = 6,
		left_hand = 7,   // shield
		right_hand = 8,  // one-handed weapon
		two_hand = 9,    // bow / two-handed
		right_finger = 10,
		left_finger = 11,
		back = 12,       // cape
		bow = 13,        // occupies both hands and draws as the weapon (HB-0460, HB-0571)
		finger = 14,     // a ring: an ITEM's position only, worn in right_finger (10) or left_finger (11)
		full_body = 15,  // a body suit: replaces every armor / clothing slot, keeps neck, fingers and hands
	};

	// True for a slot an armor or clothing piece covers: what a full_body piece replaces, and is replaced by.
	[[nodiscard]] constexpr bool covered_by_full_body(equip_position position)
	{
		return position == equip_position::head || position == equip_position::body ||
		       position == equip_position::under_armor || position == equip_position::pants ||
		       position == equip_position::feet || position == equip_position::back;
	}

	// The finger a ring goes on when the player names none: the right if free, else the left, else it replaces the right.
	[[nodiscard]] constexpr equip_position choose_finger_slot(bool right_taken, bool left_taken)
	{
		if (right_taken && !left_taken)
		{
			return equip_position::left_finger;
		}
		return equip_position::right_finger;
	}

	// Does an item whose position is item_position go into the worn slot worn_slot? A ring fits either finger.
	[[nodiscard]] constexpr bool fits_slot(equip_position item_position, equip_position worn_slot)
	{
		if (item_position == equip_position::finger)
		{
			return worn_slot == equip_position::right_finger || worn_slot == equip_position::left_finger;
		}
		return item_position != equip_position::none && item_position == worn_slot;
	}

	// True for a slot that fills both hands: a two-hander or a bow. Neither sits beside a shield or a weapon.
	[[nodiscard]] constexpr bool occupies_both_hands(equip_position position)
	{
		return position == equip_position::two_hand || position == equip_position::bow;
	}

	// True for a slot that fills a hand at all: either hand alone, or both.
	[[nodiscard]] constexpr bool occupies_a_hand(equip_position position)
	{
		return position == equip_position::left_hand || position == equip_position::right_hand ||
		       occupies_both_hands(position);
	}

	// True for the slot a swung melee weapon sits in: the right hand, or both hands for a two-hander (HB-0630).
	[[nodiscard]] constexpr bool is_melee_weapon_slot(equip_position position)
	{
		return position == equip_position::right_hand || position == equip_position::two_hand;
	}

	// May two items be worn together? Not in the same slot, and a both-hands piece shares the hands with nothing.
	[[nodiscard]] constexpr bool equip_positions_clash(equip_position first, equip_position second)
	{
		if (first == equip_position::none || second == equip_position::none)
		{
			return false;
		}
		if (first == second)
		{
			return true;
		}
		if ((first == equip_position::full_body && covered_by_full_body(second)) ||
		    (second == equip_position::full_body && covered_by_full_body(first)))
		{
			return true;
		}
		return (occupies_both_hands(first) && occupies_a_hand(second)) ||
		       (occupies_both_hands(second) && occupies_a_hand(first));
	}

	// What an item is made of - drives durability / breakage / repair / sound, for equippable and
	// non-equippable items alike (a potion is glass). Grown as items are added.
	enum class material_type : std::uint8_t
	{
		none = 0,
		metal = 1,
		wood = 2,
		glass = 3,   // potions and other breakable vessels
		cloth = 4,   // shirts, trousers, robes
		leather = 5, // boots, light armor
		meat = 6,    // meat food
		bread = 7,   // bread food
		fish = 8,    // fish food
		paper = 9,   // scrolls (HB-0524)
		rock = 10,   // non-metal mined matter (coal)
		gemstone = 11, // cut or raw gemstone (crystal, ruby, ...)
		plant = 12,    // a picked herb: flower, root, berry or mushroom (HB-0815)
		body_part = 13, // animal body part: bone, tooth, claw, organ, hair, jelly (HB-0831)
		// chain, plate, ... added as items need them
	};

	// The broad category of an item. Grown as items are added.
	enum class item_type : std::uint8_t
	{
		none = 0,
		weapon = 1,
		armor = 2,      // defensive equipment (shields, helms, body plate, ...)
		consumable = 3, // used up on activation (potions, scrolls, food) - carries a use-effect
		currency = 4,   // gold and other money - stacks freely and is EXEMPT from the bag item cap
		clothing = 5,   // worn garments (shirts, trousers, footwear); like armor, MAY carry defense
		resource = 6,   // crafting / drop materials (slime jelly, mushrooms); stacks, not equippable
		ammunition = 7, // carried in the bag and used up by a ranged weapon (arrows); stacks, not equippable
		tool = 8,       // a gathering / crafting implement (pickaxe, fishing pole)
		accessory = 9,  // jewellery worn for its effects (necklaces, rings)
		// quest, ... added as items need them (food is a CONSUMABLE with sub_type food + a meat/bread material)
	};

	// The specific kind within an item_type (flat across all types). Grown as items are added.
	enum class item_sub_type : std::uint8_t
	{
		none = 0,
		dagger = 1,
		shield = 2,
		potion = 3,   // a drinkable consumable
		retired_feet = 4, // no item since boots moved to 31 (HB-0514); kept so 4 is never reused
		shirt = 5,    // torso garment
		leggings = 6, // leg garment (trousers, skirt)
		food = 7,     // edible consumable (meat, bread, ...); the specific food is the material
		cape = 8,     // back garment / cloak (armor, back slot)
		hat = 9,      // headgear (wizard hat, ...; armor, head slot)
		bow = 10,     // ranged weapon that consumes ammunition (weapon, two-hand slot)
		arrow = 11,   // bow ammunition (ammunition)
		wand = 12,    // the wand and staff family: right-hand wands, two-handed battle staffs; casts with hands busy (weapon)
		short_sword = 13,    // weapon, right-hand slot
		long_sword = 14,     // weapon
		one_handed_axe = 15, // weapon, right-hand slot
		pickaxe = 16,        // tool (mining)
		hammer = 17,         // weapon or tool
		helmet = 18,         // armor, head slot
		chestplate = 19,     // armor, body slot
		robe = 20,           // clothing, body slot
		hauberk = 21,        // armor, under_armor slot
		shoes = 22,          // clothing, feet slot
		necklace = 23,       // accessory, neck slot
		ring = 24,           // accessory, finger
		fishing_pole = 25,   // tool (fishing)
		body_suit = 26,      // clothing, full_body
		fish = 27,           // consumable food or resource; the specific fish is the material
		two_handed_axe = 28, // weapon, two-hand slot; the axe family (HB-0491)
		fencing = 29,        // weapon (rapier, ...); the sword family (HB-0491)
		angelic_pendant = 30, // armor, neck slot; the six angel pendants (HB-0512)
		boots = 31,           // armor, feet slot (HB-0514)
		scroll = 32,          // consumable read from the bag; its effect casts a spell (HB-0524)
		gold = 33,            // currency: THE wallet currency (HB-0468); exactly one items row carries it
		gem = 34,             // resource, a mined gem (HB-0662); refined by a future Jeweler
		ore = 35,             // resource, a mined ore or coal; the metal, if any, is the material
		log = 36,             // resource, a log cut from a tree by Wood Gathering (HB-0750)
		plank = 37,           // resource, wooden planks made from logs (HB-0750)
		herb = 38,            // resource, a wild plant picked by Herbalism (HB-0815)
		creature_part = 39,   // resource, a part taken from a creature, sold to merchants (HB-0831)
		recipe_note = 40,     // consumable read from the bag; its effect teaches a recipe (HB-0834)
		// sword, axe, plate, ... added as items need them
	};

	// Finds THE gold item in data (HB-0468): the one row of item_type currency and sub-type gold. Feed it every item
	// row (server definitions, client cache); unique() is empty unless exactly one row matched.
	class gold_item_finder
	{
	public:
		void add(int item_id, int type, int sub_type)
		{
			if (type == static_cast<int>(item_type::currency) && sub_type == static_cast<int>(item_sub_type::gold))
			{
				m_first_id = m_count == 0 ? item_id : m_first_id;
				++m_count;
			}
		}

		[[nodiscard]] std::size_t count() const { return m_count; }
		[[nodiscard]] std::optional<int> unique() const
		{
			return m_count == 1 ? std::optional<int>(m_first_id) : std::nullopt;
		}

	private:
		int m_first_id = 0;
		std::size_t m_count = 0;
	};

	// How an item is bound (hb_world items.bind_type, HB-0502): a bound item cannot be dropped or given away.
	enum class item_bind : std::uint8_t
	{
		none = 0,
		soulbound_on_pickup = 1, // to the character once held
		soulbound_on_equip = 2,  // free until first worn, then to the character (player_items.is_soulbound)
		account_bound = 3,       // to the account
	};

	// A robe reaches the feet, so it is never worn over a pants piece (user rule, 2026-10-12): true when one of the two
	// is a robe (by sub-type, in whatever slot) and the other sits in the pants slot.
	[[nodiscard]] constexpr bool robe_excludes_pants(equip_position first_slot, int first_sub_type,
	                                                 equip_position second_slot, int second_sub_type)
	{
		const int robe = static_cast<int>(item_sub_type::robe);
		return (first_sub_type == robe && second_slot == equip_position::pants) ||
		       (second_sub_type == robe && first_slot == equip_position::pants);
	}

	// May two worn pieces sit together? Their slots must not clash, and a robe never goes with pants. Equipping
	// one takes off every worn piece this is true for (the server rule; the client predicts with it).
	[[nodiscard]] constexpr bool worn_pieces_clash(equip_position first_slot, int first_sub_type,
	                                               equip_position second_slot, int second_sub_type)
	{
		return equip_positions_clash(first_slot, second_slot) ||
		       robe_excludes_pants(first_slot, first_sub_type, second_slot, second_sub_type);
	}

	// A set's bonus when enough of its pieces are worn (item_set_definitions.bonus_kind, HB-0465). none = no bonus.
	enum class item_set_bonus : std::uint8_t
	{
		none = 0,
		hero_item_flameburst = 1, // VISUAL ONLY: the flameburst plays on the wearer at each attack and successful cast
		dark_knight_shadow = 2,   // VISUAL ONLY, persistent: a smoke trail while moving, a shimmer when still
	};

	// True for a visual that plays per attack or cast (rides the attack/cast set_bonus flag); a persistent one never.
	[[nodiscard]] constexpr bool is_per_attack_set_bonus(item_set_bonus bonus)
	{
		return bonus == item_set_bonus::hero_item_flameburst;
	}

	// items.required_faction travels as 0 when NULL: the item serves every faction.
	inline constexpr int any_faction_restriction = 0;

	// True when a player of `player_faction` (a game::faction value) may obtain or wear an item with this restriction
	// (HB-0463). Shared so the server rule and the client's up-front block use one predicate.
	[[nodiscard]] inline bool faction_can_use(int faction_restriction, int player_faction)
	{
		return faction_restriction == any_faction_restriction || faction_restriction == player_faction;
	}

	// Whether a garment is restricted to one sex (items.sex_restriction), numbered appearance sex + 1 so the check is
	// a compare; any = either.
	enum class sex_requirement : std::uint8_t
	{
		any = 0,
		male = 1,   // wearer must be male (appearance sex 0)
		female = 2, // wearer must be female (appearance sex 1)
	};

	// True when a wearer of the given appearance sex (0 = male, 1 = female) may wear an item with this
	// restriction. Shared so the server rule and the client's up-front block use one predicate.
	[[nodiscard]] inline bool sex_can_wear(int sex_restriction, int wearer_sex)
	{
		return sex_restriction == static_cast<int>(sex_requirement::any) || sex_restriction == wearer_sex + 1;
	}

	// Where an owned item instance lives (hb_player player_items.location).
	enum class item_location : std::uint8_t
	{
		inventory = 0,
		equipped = 1,
		storage = 2,
		mail = 3, // an attachment of hb_player mail_letters (player_items.mail_letter_id), held by the letter's holder
	};

	// HB-0885: where a whole item's one live copy is (hb_player item_provenance.holder_kind); item_quarantine.source_kind
	// uses the first three. Both servers write it. Never renumber a value.
	enum class item_holder : std::int64_t
	{
		player_items = 1,
		ground_items = 2,
		buyback_history = 3,
		quarantined = 4,
		destroyed = 5, // a destroyed piece of equipment, kept for the record
		folded = 6,    // HB-0898: its type became stackable, so it folded into a stack; the uiid is retired
	};

	// HB-0898: a whole item's identity (hb_player item_provenance.uiid), minted once and never re-issued; 0 = none,
	// a stack. A distinct type so it never mixes with a player_items row id.
	enum class item_uiid : std::uint32_t
	{
		none = 0,
	};

	// WHEN a configured item effect fires (item_effects.trigger_type); none = never (an unused row).
	enum class effect_trigger : std::uint8_t
	{
		none = 0,
		on_item_use = 1,     // using the item from the bag (a potion drunk, a scroll read)
		on_cast = 2,         // each spell the wearer casts while the item is EQUIPPED (a wand's mana save, its bonus)
		// an ability the wearer switches on with the special-ability key while the item is worn; lifetime_seconds is
		// how long it stays on, cooldown_ms the wait after it ends (and after the item goes on) before it can be
		// switched on again
		on_equipped_use = 3,
		on_equip = 4,        // the item being EQUIPPED: active while worn, undone when it comes off (a pendant's pet)
		on_attack = 5,       // each melee swing that hits a target while the item is EQUIPPED (HB-0630)
	};

	// WHAT a configured item effect does (item_effects.kind), STABLE; 0 = nothing. Not the item_effects row id: a row
	// is one configured effect (a kind, a trigger and a value band), and many rows may share a kind.
	enum class item_effect : std::uint8_t
	{
		none = 0,
		heal = 1,               // on_item_use: restore HP by a rolled amount in [value_min, value_max]
		satiate_hunger = 2,     // on_item_use: restore hunger by a rolled PERCENT in [value_min, value_max] of max
		magic_damage_bonus = 3, // on_cast: the wearer's spell damage gains value_min percent (15 = x1.15)
		mana_save = 4,          // on_cast: the wearer's spells cost value_min percent less (caster_gear.h)
		magic_damage_penalty = 5, // on_cast: the wearer's spell damage loses value_min percent (10 = x0.90)
		summon_pet = 6,         // on_equip: the wearer's pet; pet_id = pets_registry pet id, pet_tier = tier
		restore_mana = 7,       // on_item_use: restore MP by a rolled amount in [value_min, value_max] (HB-0450)
		restore_stamina = 8,    // on_item_use: restore SP by a rolled amount in [value_min, value_max] (HB-0450)
		cure_poison = 9,        // on_item_use: removes the poison status (HB-0466)
		cast_on_self = 10,      // on_item_use: casts spell_id on the user, free of mana and wind-up (HB-0524)
		dye_item = 11,          // on_item_use: sets a held is_dyable item's color_id (usage 6 id; 0 = normal) (HB-0597)
		cast_on_attack = 12,    // on_attack: casts spell_id at the struck target for item_effects.mana_cost, no wind-up or cooldown (HB-0630)
		grants_spell_while_equipped = 13, // on_equip: the wearer may cast spell_id while the item is worn, unlearned (HB-0643)
		// on_item_use: places gameobject_id for lifetime_seconds (not a range); the item is not consumed (HB-0660)
		places_gameobject = 14,
		// HB-0770 combat stats, all on_equip with a fixed value_min (combat_stats_contract.md sect. 1.3):
		hit_ratio_bonus = 15,            // + hit ratio points
		dodge_bonus = 16,                // + dodge points; ignored on a shield
		defense_bonus = 17,              // + flat defense (on a location piece only where it is struck)
		defense_percent_bonus = 18,      // + percent on the struck base piece defense
		physical_absorb = 19,            // percent of a landed physical blow absorbed, under the shared absorb cap
		critical_damage_bonus = 20,      // + percent on a player critical's damage
		block_chance_bonus = 21,         // + block chance points; counts on a shield only
		block_chance_percent_bonus = 22, // + percent on the mastery-scaled base block chance; on a shield only
		// HB-0834 alchemy, all on_item_use:
		rejuvenate = 23,    // restore HP and MP by one fixed PERCENT (value_min = value_max) of each max
		remove_status = 24, // removes the status status_effect_id (a named column)
		learn_recipe = 25,  // teaches recipe_id (a named column) from a recipe note; the note is consumed
		opens_alchemy = 26, // opens the alchemy dialog; the bowl is not consumed
		// HB-0840 affix kinds (shared/game/affix.h; an affix acts through its own item_effects row, contracts F.9):
		weapon_damage_bonus = 27,      // on_equip: + value_min flat damage on the weapon's min and max
		// on_attack: proc_chance per landed hit to apply status_effect_id for lifetime_seconds, ticks value_min..value_max
		poison_on_hit = 28,
		critical_strike_capacity = 29, // on_equip: + value_min max critical strikes
		attack_speed_percent = 30,     // on_equip: + value_min % attack speed (melee and bow)
		durability_percent = 31,       // on_equip: + value_min % max durability of this copy
		// HB-0840 phase G (1999):
		weapon_damage_dice_sides = 32, // on_equip: + value_min sides per die, so the max rises by value x damage_dice
		physical_absorb_location = 33, // on_equip: + value_min absorb on the piece's own hit location (cap 80)
		// HB-0856 special items (special_items_contracts.md S.1); the four abilities are on_equipped_use:
		ability_half_health_strike = 34,    // a blow on a player deals at least half their current HP
		ability_status_on_hit = 35,         // a blow on a player applies status_effect_id for value_min seconds
		ability_break_attacker_weapon = 36, // a player's blow on the wearer breaks the weapon it was struck with
		ability_untouchable = 37,           // players cannot harm the wearer
		max_hp_penalty_percent = 38,        // on_equip: value_min percent of max HP removed (1..99)
		damage_bonus_by_day = 39,           // on_equip: + value_min flat swing damage in the day phase
		damage_bonus_at_night = 40,         // on_equip: + value_min flat swing damage outside the day phase
		damage_percent_vs_category = 41,    // on_equip: + value_min percent damage vs creature_category_id
		melee_reach_tiles = 42,             // on_equip: basic-swing reach of value_min tiles (2..8)
		// HB-0846 / HB-0850 (item_affixes_contracts_h.md H.3), all on_equip:
		damage_to_mana = 43,                // value_min percent of a surviving blow's HP loss returned as MP (capped by world config)
		health_recovery_percent = 44,       // + value_min percent on each HP regen tick
		mana_recovery_percent = 45,         // + value_min percent on each MP regen tick
		stamina_recovery_percent = 46,      // + value_min percent on each SP regen tick
		// HB-0488: per-element absorb, on_equip: value_min percent of a landed hit of that element, under the shared cap
		magic_absorb = 47,
		earth_absorb = 48,
		lightning_absorb = 49,
		fire_absorb = 50,
		ice_absorb = 51,
		// HB-0776: stat bonuses, on_equip: + value_min on the wearer's full stats (above the per-stat cap allowed)
		strength_bonus = 52,
		vitality_bonus = 53,
		dexterity_bonus = 54,
		intelligence_bonus = 55,
		magic_bonus = 56,
		spirit_bonus = 57,
		agility_bonus = 58,
	};
	// The last kind: the schema's item_effects.kind CHECK reads its upper bound from here.
	inline constexpr item_effect item_effect_last = item_effect::agility_bonus;

	// The activated (on_equipped_use) kinds: one worn item at a time may carry one (special_items_contracts.md E.2).
	inline constexpr std::array special_ability_kinds = {
		item_effect::ability_half_health_strike, item_effect::ability_status_on_hit,
		item_effect::ability_break_attacker_weapon, item_effect::ability_untouchable};

	[[nodiscard]] constexpr bool is_special_ability(item_effect kind)
	{
		for (const item_effect ability : special_ability_kinds)
		{
			if (ability == kind)
			{
				return true;
			}
		}
		return false;
	}

	// Kind 38's bound: a penalty never removes the whole pool.
	inline constexpr int max_hp_penalty_percent_max = 99;
	// Kind 42's bounds in tiles (1999 used 4).
	inline constexpr int melee_reach_tiles_min = 2;
	inline constexpr int melee_reach_tiles_max = 8;

	// A worn item's world-sprite pulse (items.glow): the 1999 weapon glare codes. The inventory never shows it.
	enum class item_glow : std::uint8_t
	{
		none = 0,
		red = 1,
		green = 2,
		blue = 3,
	};
	// items.glow is a glow id keyed in the client's item_glows.json: the enum names only the first ids, and any u8 is
	// valid (it rides the wire as one byte). The schema's CHECK upper bound and the server's range check read this.
	inline constexpr int item_glow_id_max = std::numeric_limits<std::uint8_t>::max();

	// HB-0843 uniqueness groups (unique_groups.scope): what a group's max_count limits. Owned counts the bag and the
	// worn items together (never the warehouse or the mailbox); equipped counts the worn items.
	enum class unique_scope : std::uint8_t
	{
		owned = 1,
		equipped = 2,
	};
	inline constexpr unique_scope unique_scope_first = unique_scope::owned;
	inline constexpr unique_scope unique_scope_last = unique_scope::equipped;
	// unique_groups.max_count rides the wire as a u8; a group of 0 would forbid the item outright
	inline constexpr int unique_group_max_count_min = 1;
	inline constexpr int unique_group_max_count_max = std::numeric_limits<std::uint8_t>::max();
	// unique_groups.id rides notices and the cache as a u16
	inline constexpr int unique_group_id_max = std::numeric_limits<std::uint16_t>::max();

	// The named item_effects columns of one row (HB-0665); NULL reads as 0. The kind decides which are used.
	struct effect_named_values
	{
		int spell_id = 0;          // kinds 10 / 12 / 13
		int pet_id = 0;            // kind 6
		int pet_tier = 0;          // kind 6
		int gameobject_id = 0;     // kind 14
		int color_id = 0;          // kind 11 (0 = normal)
		int lifetime_seconds = 0;  // kind 14
		int status_effect_id = 0;  // kinds 24 / 28 / 35
		int recipe_id = 0;         // kind 25
		int creature_category_id = 0; // kind 41
	};

	// The wire's value pair for a row: the named columns folded back into the {value_min, value_max} the cache has
	// always carried, so the client is unchanged. Other kinds pass their real band through.
	[[nodiscard]] constexpr std::pair<int, int> effect_wire_values(int kind, const effect_named_values& named,
	                                                              int value_min, int value_max)
	{
		switch (static_cast<item_effect>(kind))
		{
		case item_effect::summon_pet:
			return {named.pet_id, named.pet_tier};
		case item_effect::cast_on_self:
		case item_effect::cast_on_attack:
		case item_effect::grants_spell_while_equipped:
			return {named.spell_id, named.spell_id};
		case item_effect::dye_item:
			return {named.color_id, named.color_id};
		case item_effect::places_gameobject:
			return {named.gameobject_id, named.lifetime_seconds};
		case item_effect::remove_status:
			return {named.status_effect_id, named.status_effect_id};
		case item_effect::learn_recipe:
			return {named.recipe_id, named.recipe_id};
		default:
			return {value_min, value_max};
		}
	}

	// An item's effect slots (items.effect_id1..effect_id4), each an item_effects row id; 0 = an empty slot.
	inline constexpr std::size_t item_effect_slot_count = 4;
	inline constexpr int no_item_effect = 0;
	// items.damage_dice (HB-0840 G.6): a weapon's 1999 dice count, 1 when none is authored.
	inline constexpr int single_damage_die = 1;
	// The slots' columns, in slot order (both servers read them).
	inline constexpr std::array<std::string_view, item_effect_slot_count> item_effect_slot_columns = {
		"effect_id1", "effect_id2", "effect_id3", "effect_id4"};

	// Every kind that does something, for the reverse lookup below; append with the enum.
	inline constexpr std::array item_effect_kinds = {
		item_effect::heal, item_effect::satiate_hunger, item_effect::magic_damage_bonus, item_effect::mana_save,
		item_effect::magic_damage_penalty, item_effect::summon_pet, item_effect::restore_mana,
		item_effect::restore_stamina, item_effect::cure_poison, item_effect::cast_on_self, item_effect::dye_item,
		item_effect::cast_on_attack, item_effect::grants_spell_while_equipped, item_effect::places_gameobject,
		item_effect::hit_ratio_bonus, item_effect::dodge_bonus, item_effect::defense_bonus,
		item_effect::defense_percent_bonus, item_effect::physical_absorb, item_effect::critical_damage_bonus,
		item_effect::block_chance_bonus, item_effect::block_chance_percent_bonus, item_effect::rejuvenate,
		item_effect::remove_status, item_effect::learn_recipe, item_effect::opens_alchemy,
		item_effect::weapon_damage_bonus, item_effect::poison_on_hit, item_effect::critical_strike_capacity,
		item_effect::attack_speed_percent, item_effect::durability_percent, item_effect::weapon_damage_dice_sides,
		item_effect::physical_absorb_location, item_effect::ability_half_health_strike,
		item_effect::ability_status_on_hit, item_effect::ability_break_attacker_weapon, item_effect::ability_untouchable,
		item_effect::max_hp_penalty_percent, item_effect::damage_bonus_by_day, item_effect::damage_bonus_at_night,
		item_effect::damage_percent_vs_category, item_effect::melee_reach_tiles, item_effect::damage_to_mana,
		item_effect::health_recovery_percent, item_effect::mana_recovery_percent, item_effect::stamina_recovery_percent,
		item_effect::magic_absorb, item_effect::earth_absorb, item_effect::lightning_absorb, item_effect::fire_absorb,
		item_effect::ice_absorb, item_effect::strength_bonus, item_effect::vitality_bonus,
		item_effect::dexterity_bonus, item_effect::intelligence_bonus, item_effect::magic_bonus,
		item_effect::spirit_bonus, item_effect::agility_bonus};

	// The kind's localization key segment: 'effect.<key>.description'. Empty for none or an unknown code.
	[[nodiscard]] constexpr std::string_view item_effect_key(item_effect kind)
	{
		switch (kind)
		{
		case item_effect::heal:
			return "heal";
		case item_effect::satiate_hunger:
			return "satiate_hunger";
		case item_effect::magic_damage_bonus:
			return "magic_damage_bonus";
		case item_effect::mana_save:
			return "mana_save";
		case item_effect::magic_damage_penalty:
			return "magic_damage_penalty";
		case item_effect::summon_pet:
			return "summon_pet";
		case item_effect::restore_mana:
			return "restore_mana";
		case item_effect::restore_stamina:
			return "restore_stamina";
		case item_effect::cure_poison:
			return "cure_poison";
		case item_effect::cast_on_self:
			return "cast_on_self";
		case item_effect::dye_item:
			return "dye_item";
		case item_effect::cast_on_attack:
			return "cast_on_attack";
		case item_effect::grants_spell_while_equipped:
			return "grants_spell_while_equipped";
		case item_effect::places_gameobject:
			return "places_gameobject";
		case item_effect::hit_ratio_bonus:
			return "hit_ratio_bonus";
		case item_effect::dodge_bonus:
			return "dodge_bonus";
		case item_effect::defense_bonus:
			return "defense_bonus";
		case item_effect::defense_percent_bonus:
			return "defense_percent_bonus";
		case item_effect::physical_absorb:
			return "physical_absorb";
		case item_effect::critical_damage_bonus:
			return "critical_damage_bonus";
		case item_effect::block_chance_bonus:
			return "block_chance_bonus";
		case item_effect::block_chance_percent_bonus:
			return "block_chance_percent_bonus";
		case item_effect::rejuvenate:
			return "rejuvenate";
		case item_effect::remove_status:
			return "remove_status";
		case item_effect::learn_recipe:
			return "learn_recipe";
		case item_effect::opens_alchemy:
			return "opens_alchemy";
		case item_effect::weapon_damage_bonus:
			return "weapon_damage_bonus";
		case item_effect::poison_on_hit:
			return "poison_on_hit";
		case item_effect::critical_strike_capacity:
			return "critical_strike_capacity";
		case item_effect::attack_speed_percent:
			return "attack_speed_percent";
		case item_effect::durability_percent:
			return "durability_percent";
		case item_effect::weapon_damage_dice_sides:
			return "weapon_damage_dice_sides";
		case item_effect::physical_absorb_location:
			return "physical_absorb_location";
		case item_effect::ability_half_health_strike:
			return "ability_half_health_strike";
		case item_effect::ability_status_on_hit:
			return "ability_status_on_hit";
		case item_effect::ability_break_attacker_weapon:
			return "ability_break_attacker_weapon";
		case item_effect::ability_untouchable:
			return "ability_untouchable";
		case item_effect::max_hp_penalty_percent:
			return "max_hp_penalty_percent";
		case item_effect::damage_bonus_by_day:
			return "damage_bonus_by_day";
		case item_effect::damage_bonus_at_night:
			return "damage_bonus_at_night";
		case item_effect::damage_percent_vs_category:
			return "damage_percent_vs_category";
		case item_effect::melee_reach_tiles:
			return "melee_reach_tiles";
		case item_effect::damage_to_mana:
			return "damage_to_mana";
		case item_effect::health_recovery_percent:
			return "health_recovery_percent";
		case item_effect::mana_recovery_percent:
			return "mana_recovery_percent";
		case item_effect::stamina_recovery_percent:
			return "stamina_recovery_percent";
		case item_effect::magic_absorb:
			return "magic_absorb";
		case item_effect::earth_absorb:
			return "earth_absorb";
		case item_effect::lightning_absorb:
			return "lightning_absorb";
		case item_effect::fire_absorb:
			return "fire_absorb";
		case item_effect::ice_absorb:
			return "ice_absorb";
		case item_effect::strength_bonus:
			return "strength_bonus";
		case item_effect::vitality_bonus:
			return "vitality_bonus";
		case item_effect::dexterity_bonus:
			return "dexterity_bonus";
		case item_effect::intelligence_bonus:
			return "intelligence_bonus";
		case item_effect::magic_bonus:
			return "magic_bonus";
		case item_effect::spirit_bonus:
			return "spirit_bonus";
		case item_effect::agility_bonus:
			return "agility_bonus";
		case item_effect::none:
			break;
		}
		return {};
	}

	// The kind a localization key segment names (item_effect_key's inverse); nullopt for none.
	[[nodiscard]] constexpr std::optional<item_effect> item_effect_of_key(std::string_view key)
	{
		for (const item_effect kind : item_effect_kinds)
		{
			if (item_effect_key(kind) == key)
			{
				return kind;
			}
		}
		return std::nullopt;
	}

	// HB-0770: where a physical blow lands on a player (combat_stats_contract.md sect. 1.6). STABLE: these codes are
	// the combat_stats defense array order. A creature has no locations.
	enum class hit_location : std::uint8_t
	{
		body = 0,
		legs = 1,
		arms = 2,
		head = 3,
		shield = 4,
	};
	inline constexpr std::size_t hit_location_count = 5;
	// The four armor locations, every one but the shield; a full_body piece counts at each.
	inline constexpr std::array<hit_location, 4> armor_hit_locations = {hit_location::body, hit_location::legs,
	                                                                    hit_location::arms, hit_location::head};
	inline constexpr int percent_whole = 100; // a percent of the whole (100% = all of it)

	// HB-0770: the least a flat defense cut rolls, shared by the server's resolve and the client's sheet:
	// max(1, ceil(cut x roll_min_pct / 100)), never over the cut; 0 for a cut of 0. The percent clamps to 0..100.
	[[nodiscard]] constexpr int defense_roll_floor(int cut, int roll_min_pct)
	{
		constexpr int lowest_floor = 1; // a rolled cut is at least 1
		if (cut <= 0)
		{
			return 0;
		}
		const std::int64_t scaled = static_cast<std::int64_t>(cut) * std::clamp(roll_min_pct, 0, percent_whole);
		const int ceiling = static_cast<int>((scaled + percent_whole - 1) / percent_whole);
		return std::min(cut, std::max(lowest_floor, ceiling));
	}

	// The location a worn piece guards, or nullopt for one that guards none (neck, weapons, fingers, back). A
	// full_body suit answers body; the caller spreads it over armor_hit_locations.
	[[nodiscard]] constexpr std::optional<hit_location> hit_location_of(equip_position position, int sub_type)
	{
		switch (position)
		{
		case equip_position::body:
		case equip_position::full_body:
			return hit_location::body;
		case equip_position::pants:
		case equip_position::feet:
			return hit_location::legs;
		case equip_position::under_armor:
			return hit_location::arms;
		case equip_position::head:
			return hit_location::head;
		case equip_position::left_hand:
			if (sub_type == static_cast<int>(item_sub_type::shield))
			{
				return hit_location::shield;
			}
			return std::nullopt;
		default:
			return std::nullopt;
		}
	}

} // namespace hb::shared::game
