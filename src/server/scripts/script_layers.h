#pragma once

#include "server/scripts/script_types.h"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <optional>
#include <string_view>

// The two layers the script host calls OUT to (HB-0395, plan creature_scripting sect. 2b and 5a), implemented by
// the settings / state / text side and installed with script_host::set_state_source / set_text_sink. Until one
// is installed the host runs without it: no instance is given saved state, and text calls are dropped.

namespace hb::server::scripts
{

	class script_entry;
	enum class entity_modifier_id : std::uint16_t;

	// Which entity an instance belongs to, as a state file keys it (plan sect. 5a).
	struct instance_key
	{
		// A creature's guid, an item's guid, a map's id; 0 for a global event script's one instance.
		std::uint64_t durable_id = 0;
		// Whether the entity comes back after a reboot under that id: a fixed-spawn creature, an item, a map and
		// the world do; a random spawn and a summon do not, so their instances keep no state.
		bool persisted = false;
	};

	// SAVED STATE, read at boot by the state layer and asked here as each instance is built.
	class script_state_source
	{
	public:
		virtual ~script_state_source() = default;

		// What `entry`'s state file saved for this entity, or nullptr: the instance starts fresh. The host hands it
		// to script::load_state right after the instance is constructed, before its initialize.
		[[nodiscard]] virtual const nlohmann::json* saved_state(const script_entry& entry,
		                                                        std::uint64_t durable_id) const = 0;
		// The modifier a persisted creature carried before the reboot (plan sect. 2c), or nullopt: a resumed
		// creature is never rolled, so nullopt brings it back plain.
		[[nodiscard]] virtual std::optional<entity_modifier_id> saved_modifier(std::uint32_t creature_guid) const = 0;
		// A modifier landed on a persisted creature: its state file should be written soon (debounced), so a crash
		// loses at most the last moment's assignments.
		virtual void modifier_assigned(const script_entry& modifier, std::uint32_t creature_guid) = 0;
	};

	// TEXT: subtitles, notices and announcements, by the calling script's localization key or raw text (plan
	// sect. 2b). The host's world bridge forwards script_world's text calls here.
	class script_text_sink
	{
	public:
		virtual ~script_text_sink() = default;

		// The caller's own line on this creature; a colour of nullopt is "no colour" on the wire (the client's gold).
		virtual void set_subtitle(std::uint32_t creature_guid, const script_entry& caller, std::string_view key,
		                          std::optional<subtitle_colour> colour) = 0;
		virtual void clear_subtitle(std::uint32_t creature_guid, const script_entry& caller) = 0;
		virtual void notify(std::uint32_t player_id, const script_entry& caller, std::string_view key) = 0;
		virtual void announce(const script_entry& caller, std::string_view key) = 0;
		// The creature left the world (remove_npc): every line it carried goes with it.
		virtual void creature_removed(std::uint32_t creature_guid) = 0;
	};

} // namespace hb::server::scripts
