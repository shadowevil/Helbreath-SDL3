#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

// The script framework's plain vocabulary (HB-0395, plan creature_scripting sect. 2-3): no behaviour, no includes
// beyond the standard library, so npc.h and the hook headers can take it cheaply.

namespace hb::server::scripts
{

	// What a subscriber hands back. end_chain only means the later scripts on this entity are not asked; it never
	// changes the game (every effect is a named field of the hook). The reference fields as they stand are final.
	enum class hook_flow : std::uint8_t
	{
		continue_chain,
		end_chain,
	};

	// The six kinds of script. The kind is the prefix of the script's settings and state file names.
	enum class script_type : std::uint8_t
	{
		entity,          // one creature type
		behavior,        // one or many creature types, at most one behavior per type
		entity_modifier, // many creature types, picked per spawn by weight
		item,            // one item type, an instance per item
		map,             // one map
		world,           // no entity: one instance for the world
	};
	inline constexpr std::size_t script_type_count = 6;

	// <prefix>_<name>.json (plan sect. 5): the prefix a kind's files carry.
	[[nodiscard]] constexpr std::string_view script_type_prefix(script_type type)
	{
		switch (type)
		{
		case script_type::entity:
			return "entity";
		case script_type::behavior:
			return "behavior";
		case script_type::entity_modifier:
			return "entity_modifier";
		case script_type::item:
			return "item";
		case script_type::map:
			return "map";
		case script_type::world:
			return "world";
		}
		return "unknown";
	}

	// Every kind's ids from here up are reserved for the self-test's probe scripts (DEF_CLAUDE_TESTING); no shipped
	// script takes one. 0 is every kind's `none`.
	inline constexpr std::uint16_t probe_script_id_first = 0xF000;

	// The two opt-in flags a script sets in its own code (plan sect. 2a; the user's BossMode / SummonUse).
	struct script_flags
	{
		bool boss_mode = false;  // once woken, its creature does not fall asleep (entity and behavior scripts)
		bool summon_use = false; // a summon may roll this modifier (entity_modifier only; a summon always runs its type's
		                         // entity and behavior scripts, HB-0455)
	};

	// A named id a script uses, as its own private static constexpr copy (plan sect. 2c). Both halves are checked
	// against the catalogs at link, so a renumbered or renamed target is a fault naming the script.
	struct creature_ref
	{
		std::int32_t id = 0;
		std::string_view internal_name;
	};
	struct item_ref
	{
		std::int32_t id = 0;
		std::string_view internal_name;
	};
	struct map_ref
	{
		std::int64_t id = 0;
		std::string_view internal_name;
	};
	// A spell a script casts or names (a death blast, a caster's ladder): checked against the spell catalog at boot.
	struct spell_ref
	{
		std::int32_t id = 0;
		std::string_view internal_name;
	};

	// One reference as the link check reads it, whichever catalog it names.
	enum class reference_kind : std::uint8_t
	{
		creature,
		item,
		map,
		spell,
	};
	[[nodiscard]] constexpr std::string_view reference_kind_name(reference_kind kind)
	{
		switch (kind)
		{
		case reference_kind::creature:
			return "creature";
		case reference_kind::item:
			return "item";
		case reference_kind::map:
			return "map";
		case reference_kind::spell:
			return "spell";
		}
		return "unknown";
	}
	struct named_reference
	{
		reference_kind kind = reference_kind::creature;
		std::int64_t id = 0;
		std::string_view internal_name;

		constexpr named_reference(creature_ref ref)
			: kind(reference_kind::creature), id(ref.id), internal_name(ref.internal_name)
		{
		}
		constexpr named_reference(item_ref ref)
			: kind(reference_kind::item), id(ref.id), internal_name(ref.internal_name)
		{
		}
		constexpr named_reference(map_ref ref)
			: kind(reference_kind::map), id(ref.id), internal_name(ref.internal_name)
		{
		}
		constexpr named_reference(spell_ref ref)
			: kind(reference_kind::spell), id(ref.id), internal_name(ref.internal_name)
		{
		}
	};

	// A subtitle line's colour (plan sect. 2b). A line set without one draws in the client's 1999 gold.
	struct subtitle_colour
	{
		std::uint8_t r = 0;
		std::uint8_t g = 0;
		std::uint8_t b = 0;
	};

} // namespace hb::server::scripts
