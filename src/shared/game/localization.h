#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace hb::shared::game::localization
{

	// The unified localization table: flat keys '<identifier>.<entity>.<field>', built by the client from the raw
	// internal names on the wire; never resolved server-side (.claude/design/decisions.md, localization by ORIGIN).

	// content namespaces (the KIND a key names)
	inline constexpr std::string_view ns_item = "item";
	inline constexpr std::string_view ns_effect = "effect";
	inline constexpr std::string_view ns_archetype = "archetype";
	inline constexpr std::string_view ns_map = "map";
	inline constexpr std::string_view ns_creature = "creature";
	inline constexpr std::string_view ns_dialogue = "dialogue"; // NPC greetings / talk nodes / choice labels
	inline constexpr std::string_view ns_spell = "spell"; // spell names + tooltip descriptions (loc_spell)
	inline constexpr std::string_view ns_gameobject = "gameobject"; // placeable / world object names, keyed by gameobject id (HB-0666)
	inline constexpr std::string_view ns_status_effect = "status_effect"; // status names + descriptions (loc_status)
	inline constexpr std::string_view ns_affix = "affix"; // HB-0840: affix names (loc_affix; F.9)
	// HB-0862: creature category names, keyed by internal name (ride loc_creature)
	inline constexpr std::string_view ns_creature_category = "creature_category";

	// fields (WHICH text within an entry)
	inline constexpr std::string_view field_name = "name";
	inline constexpr std::string_view field_description = "description";
	inline constexpr std::string_view field_body = "body";   // dialogue: a greeting's / talk node's spoken text
	inline constexpr std::string_view field_label = "label"; // dialogue: a talk choice's button caption
	inline constexpr std::string_view field_role = "role";   // creature: an NPC's title line (rides loc_creature)

	// a key's three parts are joined by two dots
	inline constexpr std::size_t key_separator_count = 2;

	// Builds a localization key '<identifier>.<entity>.<field>'.
	[[nodiscard]] inline std::string key(std::string_view identifier, std::string_view entity,
	                                     std::string_view field)
	{
		std::string result;
		result.reserve(identifier.size() + entity.size() + field.size() + key_separator_count);
		result.append(identifier).append(1, '.').append(entity).append(1, '.').append(field);
		return result;
	}

} // namespace hb::shared::game::localization
