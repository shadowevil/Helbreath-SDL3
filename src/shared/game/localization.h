#pragma once

#include <string>
#include <string_view>

namespace hb::shared::game::localization
{

	// The unified localization table (world.db `localization`) is a flat key -> text store: every key is a
	// dotted, fully-qualified name '<identifier>.<entity>.<field>' - the IDENTIFIER is the content kind (item,
	// effect, ...), the ENTITY the row's raw internal name (dagger, heal, ...), the FIELD which text of it
	// (name, description). Internal names are snake_case (no dots), so the key parses unambiguously. There is no
	// separate field column/enum: a new text kind is just a new field token, and a new content kind a new
	// namespace - neither needs a schema or code change. The wire already carries the raw entity names, so the
	// client builds a key (identifier + name + field) and does ONE cache lookup; a missing key falls back to the
	// raw internal name. Server-authored content: this is the authoring home + the future cache source, NEVER
	// resolved server-side onto the wire. See .claude/design/decisions.md "Localization splits by ORIGIN".

	// content namespaces (the KIND a key names)
	inline constexpr std::string_view ns_item = "item";
	inline constexpr std::string_view ns_effect = "effect";
	inline constexpr std::string_view ns_archetype = "archetype";
	inline constexpr std::string_view ns_map = "map";
	inline constexpr std::string_view ns_creature = "creature";
	inline constexpr std::string_view ns_dialogue = "dialogue"; // NPC greetings / talk nodes / choice labels
	inline constexpr std::string_view ns_spell = "spell"; // spell names + tooltip descriptions (loc_spell)
	inline constexpr std::string_view ns_status_effect = "status_effect"; // status names + descriptions (loc_status)

	// fields (WHICH text within an entry)
	inline constexpr std::string_view field_name = "name";
	inline constexpr std::string_view field_description = "description";
	inline constexpr std::string_view field_body = "body";   // dialogue: a greeting's / talk node's spoken text
	inline constexpr std::string_view field_label = "label"; // dialogue: a talk choice's button caption
	inline constexpr std::string_view field_role = "role";   // creature: an NPC's title line (rides loc_creature)

	// Builds a localization key '<identifier>.<entity>.<field>'.
	[[nodiscard]] inline std::string key(std::string_view identifier, std::string_view entity,
	                                     std::string_view field)
	{
		std::string result;
		result.reserve(identifier.size() + entity.size() + field.size() + 2);
		result.append(identifier).append(1, '.').append(entity).append(1, '.').append(field);
		return result;
	}

} // namespace hb::shared::game::localization
