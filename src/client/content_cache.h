#pragma once

#include "chat_command_input.h"

#include "shared/game/localization.h"
#include "shared/game/object_footprint.h"
#include "shared/net/protocol.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <initializer_list>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace hb::client
{

	// The cache resources each loading phase fetches (plans/partial/cache-system.md): char-select from the login
	// server, world-enter from the world server; one list for both send sites and the startup disk load.
	namespace cache_resources
	{
		inline constexpr std::array<hb::shared::net::cache_resource, 5> char_select = {
			hb::shared::net::cache_resource::archetype_presets, hb::shared::net::cache_resource::loc_archetype,
			// loc_map too, for the character cards' map names; world_enter keeps it for a direct-to-world path
			hb::shared::net::cache_resource::loc_map,
			// the appearance palette (HB-0442): the cards and character create draw and pick from it
			hb::shared::net::cache_resource::appearance_colors,
			// HB-0544: animation timings + the hair roster, before any entity is built
			hb::shared::net::cache_resource::animation};
		inline constexpr std::array<hb::shared::net::cache_resource, 29> world_enter = {
			hb::shared::net::cache_resource::items, hb::shared::net::cache_resource::creatures,
			hb::shared::net::cache_resource::npc_dialogue, hb::shared::net::cache_resource::spells,
			hb::shared::net::cache_resource::status_effects, hb::shared::net::cache_resource::object_footprints,
			hb::shared::net::cache_resource::gameobject_interactions, hb::shared::net::cache_resource::loc_item,
			hb::shared::net::cache_resource::loc_effect, hb::shared::net::cache_resource::loc_map,
			hb::shared::net::cache_resource::loc_creature, hb::shared::net::cache_resource::loc_dialogue,
			hb::shared::net::cache_resource::loc_spell, hb::shared::net::cache_resource::loc_status,
			hb::shared::net::cache_resource::script_strings, hb::shared::net::cache_resource::appearance_colors,
			// HB-0478: the caller's own command list and its strings (empty for a player below the role)
			hb::shared::net::cache_resource::chat_commands, hb::shared::net::cache_resource::loc_chat_command,
			// HB-0489: the mastery roster and its strings
			hb::shared::net::cache_resource::masteries, hb::shared::net::cache_resource::loc_mastery,
			hb::shared::net::cache_resource::animation,
			// HB-0629: the paths (the path dialog) and their names, which the world serves at entry too
			hb::shared::net::cache_resource::archetypes, hb::shared::net::cache_resource::loc_archetype,
			// HB-0645: the profession roster (the Professions tab, the trainer offering) and its names
			hb::shared::net::cache_resource::professions, hb::shared::net::cache_resource::loc_profession,
			// HB-0661: the recipes (the cooking station window); names ride loc_item
			hb::shared::net::cache_resource::recipes,
			// HB-0666: every localization namespace no other slice claims (gameobject names today)
			hb::shared::net::cache_resource::loc_other,
			// HB-0757: the server-owned tile flags per map (the no-damage plane)
			hb::shared::net::cache_resource::map_tile_flags,
			// HB-0794: map id -> raw internal name (the Statistics tab's Travel rows)
			hb::shared::net::cache_resource::map_roster};
		inline constexpr std::array<hb::shared::net::cache_resource, hb::shared::net::max_cache_resources> all = {
			hb::shared::net::cache_resource::archetype_presets, hb::shared::net::cache_resource::loc_archetype,
			hb::shared::net::cache_resource::items, hb::shared::net::cache_resource::creatures,
			hb::shared::net::cache_resource::npc_dialogue, hb::shared::net::cache_resource::spells,
			hb::shared::net::cache_resource::status_effects, hb::shared::net::cache_resource::object_footprints,
			hb::shared::net::cache_resource::gameobject_interactions, hb::shared::net::cache_resource::loc_item,
			hb::shared::net::cache_resource::loc_effect, hb::shared::net::cache_resource::loc_map,
			hb::shared::net::cache_resource::loc_creature, hb::shared::net::cache_resource::loc_dialogue,
			hb::shared::net::cache_resource::loc_spell, hb::shared::net::cache_resource::loc_status,
			hb::shared::net::cache_resource::script_strings, hb::shared::net::cache_resource::appearance_colors,
			hb::shared::net::cache_resource::chat_commands, hb::shared::net::cache_resource::loc_chat_command,
			hb::shared::net::cache_resource::masteries, hb::shared::net::cache_resource::loc_mastery,
			hb::shared::net::cache_resource::animation, hb::shared::net::cache_resource::archetypes,
			hb::shared::net::cache_resource::professions, hb::shared::net::cache_resource::loc_profession,
			hb::shared::net::cache_resource::recipes, hb::shared::net::cache_resource::loc_other,
			hb::shared::net::cache_resource::map_tile_flags, hb::shared::net::cache_resource::map_roster};
		// the count is fixed at compile time: a phase list never outgrows the enum, and `all` names every resource
		static_assert(char_select.size() <= hb::shared::net::max_cache_resources);
		static_assert(world_enter.size() <= hb::shared::net::max_cache_resources);
		// every resource id appears in `all` exactly once: a missing, duplicated or zero-filled entry fails the build
		constexpr bool names_every_resource_once()
		{
			for (std::uint16_t id = hb::shared::net::cache_resource_first_id;
			     id < static_cast<std::uint16_t>(hb::shared::net::cache_resource::id_end); ++id)
			{
				std::size_t found = 0;
				for (const hb::shared::net::cache_resource listed : all)
				{
					found += static_cast<std::uint16_t>(listed) == id ? 1 : 0;
				}
				if (found != 1)
				{
					return false;
				}
			}
			return true;
		}
		static_assert(names_every_resource_once(), "cache_resources::all must list every cache_resource exactly once");
	} // namespace cache_resources

	// The key -> text table merged from the loc_* resources; resolve() falls back to the raw internal name, so
	// un-localized server content stays visibly raw instead of blank.
	class content_localization
	{
	public:
		// replace the whole table from the merged rows of every loc_* resource
		void reset(std::vector<hb::shared::net::localization_row> rows);

		[[nodiscard]] std::string resolve(const std::string& key, std::string_view fallback) const;
		// resolves the key '<identifier>.<entity>.<field>' (shared/game/localization.h), the common render-site shape
		[[nodiscard]] std::string resolve(std::string_view identifier, std::string_view entity,
		                                  std::string_view field, std::string_view fallback) const
		{
			return resolve(hb::shared::game::localization::key(identifier, entity, field), fallback);
		}
		[[nodiscard]] bool has(const std::string& key) const;
		[[nodiscard]] std::size_t size() const { return m_text.size(); }

	private:
		std::unordered_map<std::string, std::string> m_text;
	};

	// The hash-validated cache of server-authored static content (plans/partial/cache-system.md), persisted per
	// resource. A missing or corrupt resource degrades (raw names, no archetype presets) rather than failing.
	class content_cache
	{
	public:
		explicit content_cache(std::filesystem::path directory);

		// Host-selected, process-wide, set BEFORE the game builds its cache (HB-0568 demo): caches built after
		// it keep every blob in memory only - no directory, no disk read, no disk write. Default off.
		static void set_memory_only(bool memory_only) { s_memory_only = memory_only; }
		[[nodiscard]] bool memory_only() const { return m_memory_only; }

		// once at startup: last session's persisted blobs, so a returning client holds content before connecting
		void load(std::span<const hb::shared::net::cache_resource> resources);

		// the handshake offer: each resource with the hash of the bytes held (0 = none cached), for one locale
		[[nodiscard]] hb::shared::net::cache_sync_request build_request(
			std::string locale, std::span<const hb::shared::net::cache_resource> resources) const;

		// a handshake answer: stores every changed resource and rebuilds the views that read them; true if any changed
		bool apply(const hb::shared::net::cache_sync_response& response);
		// a server push of one resource's fresh bytes (the force-push path): bytes equal to those held do nothing,
		// others rebuild only that resource's view; true if it changed
		bool apply(const hb::shared::net::cache_update& update);

		[[nodiscard]] const content_localization& localization() const { return m_localization; }
		// the change stamp of the newest of these resources (0 = none held), so a consumer re-derives only after a
		// change to what it reads: a script string push leaves the footprints, the spell book and the audit alone
		[[nodiscard]] std::uint64_t generation_of(
			std::initializer_list<hb::shared::net::cache_resource> resources) const;
		[[nodiscard]] const std::vector<hb::shared::net::archetype_preset>& archetype_presets() const
		{
			return m_presets;
		}
		// the cached item definition for an item_id, or nullptr (the client renders a placeholder)
		[[nodiscard]] const hb::shared::net::item_cache_row* item_of(std::uint16_t item_id) const;
		// every cached item / creature template, for the command palette's value lists (HB-0570)
		[[nodiscard]] const std::unordered_map<std::uint16_t, hb::shared::net::item_cache_row>& items() const
		{
			return m_items;
		}
		[[nodiscard]] const std::unordered_map<std::uint16_t, hb::shared::net::creature_cache_row>& creatures() const
		{
			return m_creatures;
		}
		// THE gold item id found in the items cache (HB-0468); 0 when no row, or more than one, is gold
		[[nodiscard]] std::uint32_t gold_item_id() const { return m_gold_item_id; }
		// the configured item effect an item's slot names (HB-0388), or nullptr: an empty slot or a cache miss
		[[nodiscard]] const hb::shared::net::item_effect_cache_row* item_effect_of(std::uint16_t effect_id) const;
		// every item set (HB-0465); an item may sit in several, so a tooltip filters by membership
		[[nodiscard]] const std::vector<hb::shared::net::item_set_cache_row>& item_sets() const { return m_item_sets; }
		// the cached creature TEMPLATE for a template id (art display_id + internal name), or nullptr on a miss.
		[[nodiscard]] const hb::shared::net::creature_cache_row* creature_of(std::uint16_t creature_id) const;
		// the cached spell for a hb_world spell id, or nullptr before delivery (the caller draws nothing, never guesses)
		[[nodiscard]] const hb::shared::net::spell_cache_row* spell_of(std::uint16_t spell_id) const;
		// the cached status for a hb_world status_effects id (aura key, internal name, display numbers), or
		// nullptr before delivery - the same rule as spell_of
		[[nodiscard]] const hb::shared::net::status_effect_cache_row* status_effect_of(
			std::uint16_t status_effect_id) const;
		// a script string's text for its script_strings id (HB-0395), or nullptr: id 0, or not (yet) delivered - the
		// caller then draws nothing. The text is already the locale's, the key, or a raw literal (shown as is).
		[[nodiscard]] const std::string* script_string_of(std::uint16_t string_id) const;
		// the commands this session may type (HB-0478), already filtered to its role by the server
		[[nodiscard]] const chat_command_defs& chat_commands() const { return m_chat_commands; }
		// the mastery roster (HB-0489), sorted by (sort_order, id); empty before delivery
		[[nodiscard]] const std::vector<hb::shared::net::mastery_cache_row>& masteries() const { return m_masteries; }
		// the archetypes (HB-0629: the paths and the creation set), sorted by (sort_order, id); empty before delivery
		[[nodiscard]] const std::vector<hb::shared::net::archetype_cache_row>& archetypes() const
		{
			return m_archetypes;
		}
		// one archetype by id, or nullptr (an unknown id, or the cache has not arrived)
		[[nodiscard]] const hb::shared::net::archetype_cache_row* archetype_of(std::uint8_t archetype_id) const;
		// the profession roster (HB-0645), sorted by id; empty before delivery
		[[nodiscard]] const std::vector<hb::shared::net::profession_cache_row>& professions() const
		{
			return m_professions;
		}
		// the recipes (HB-0661), sorted by id; empty before delivery
		[[nodiscard]] const std::vector<hb::shared::net::recipe_cache_row>& recipes() const
		{
			return m_recipes;
		}
		// one recipe by id, or nullptr
		[[nodiscard]] const hb::shared::net::recipe_cache_row* recipe_of(std::uint32_t recipe_id) const;
		// the profession a station type's recipes train, 0 when no recipe names the station
		[[nodiscard]] std::uint16_t station_profession(std::uint8_t station_type) const;
		// one profession by id, or nullptr (an unknown id, or the cache has not arrived)
		[[nodiscard]] const hb::shared::net::profession_cache_row* profession_of(std::uint16_t profession_id) const;
		// its display name ('profession.<internal_name>.name' in loc_profession): the raw internal name when
		// un-localized, the id when the roster has not arrived
		[[nodiscard]] std::string profession_name(std::uint16_t profession_id) const;
		// its 'profession.<internal_name>.description' in loc_profession; EMPTY when the cache carries none
		[[nodiscard]] std::string profession_description(std::uint16_t profession_id) const;
		// for the boot audit of tables keyed by status name (statuses.json, status_icon_bar): a misspelled key
		// is otherwise silently inert
		[[nodiscard]] std::size_t status_effect_count() const { return m_status_effects.size(); }
		[[nodiscard]] bool has_status_named(std::string_view internal_name) const;
#ifdef DEF_CLAUDE_TESTING
		// the cached status with this internal name, or nullptr (the agent bridge's name -> id resolution)
		[[nodiscard]] const hb::shared::net::status_effect_cache_row* status_effect_named(
			std::string_view internal_name) const;
#endif
		// NPC dialogue views (decisions/npc-dialogue.md): a creature's ordered offerings (empty = not
		// interactable), a greeting or node by id (nullptr on a miss), a node's ordered choices
		[[nodiscard]] const std::vector<hb::shared::net::npc_offering_row>& offerings_of(
			std::uint16_t creature_id) const;
		[[nodiscard]] const hb::shared::net::npc_greeting_row* greeting_of(std::uint32_t greeting_id) const;
		[[nodiscard]] const hb::shared::net::npc_talk_node_row* talk_node(std::uint32_t node_id) const;
		[[nodiscard]] const std::vector<hb::shared::net::npc_talk_choice_row>& choices_of(
			std::uint32_t node_id) const;
		// the click-to-use row for a gameobject catalog type (object_appeared.gameobject_id), or nullptr: the type
		// is not interactive, or the cache has not arrived (the server validates every use regardless)
		[[nodiscard]] const hb::shared::net::gameobject_interaction_cache_row* gameobject_interaction_of(
			std::uint32_t gameobject_id) const;
		// the BLOCKED tiles of a gameobject catalog type, as offsets from its placement (HB-0321); empty when the
		// type blocks nothing or the cache has not arrived (the server's own grid is the authority regardless)
		[[nodiscard]] std::span<const hb::shared::game::footprint_offset> object_footprint_of(
			std::uint32_t gameobject_id) const;
		// HB-0655: true when the type never goes see-through behind the player (false when unlisted or not yet cached)
		[[nodiscard]] bool object_no_see_through(std::uint32_t gameobject_id) const;
		// HB-0794: a map's raw internal name (the loc_map key) by its hb_world id, or nullptr: unknown, or not delivered
		[[nodiscard]] const std::string* map_name_of(std::uint32_t map_id) const;
		// HB-0757: the server-owned flagged tiles of one map, by the map's OWN id; empty when none or not cached
		[[nodiscard]] std::span<const hb::shared::net::map_tile_flag_cache_row> map_tile_flags_of(
			std::uint32_t map_id) const;

	private:
		struct blob
		{
			std::vector<std::uint8_t> bytes;
			std::uint64_t hash = 0; // fnv1a of bytes (recomputed on every store, so it always matches the bytes)
			std::uint64_t changed_at = 0; // the m_generation its view was last rebuilt at
		};

		// resource storage
		// store one resource's bytes (memory + disk) under their fnv1a `hash`; false, storing nothing, when the
		// bytes held already hash the same
		bool store(hb::shared::net::cache_resource resource, std::vector<std::uint8_t> bytes, std::uint64_t hash);
		// stamp these resources with a new generation and rebuild the views read from them, the merged localization
		// once however many of its slices changed
		void rebuild_views(std::span<const hb::shared::net::cache_resource> changed);
		// one resource's view, from its current blob (empty when none is held)
		void rebuild_view(hb::shared::net::cache_resource resource);
		void rebuild_localization();
		void rebuild_presets();
		void rebuild_items();
		void rebuild_creatures();
		void rebuild_spells();
		void rebuild_status_effects();
		void rebuild_script_strings();
		void rebuild_gameobject_interactions();
		void rebuild_object_footprints();
		void rebuild_map_tile_flags();
		void rebuild_map_roster();
		void rebuild_appearance_colors();
		void rebuild_animation();
		void rebuild_npc_dialogue();
		void rebuild_chat_commands();
		void rebuild_masteries();
		void rebuild_archetypes();
		void rebuild_professions();
		void rebuild_recipes();
		// the bytes held for a resource, or nullptr
		[[nodiscard]] const std::vector<std::uint8_t>* bytes_of(hb::shared::net::cache_resource resource) const;
		[[nodiscard]] std::filesystem::path path_of(hb::shared::net::cache_resource resource) const;

		// resource identity and disk I/O
		// the per-locale key -> text slices (net::is_localized_cache_resource, protocol.h) merged into one
		// table; script_strings is per locale too but keyed by id, so it is not one of them
		[[nodiscard]] static bool is_key_text_slice(hb::shared::net::cache_resource resource);
		// a human-readable label for a resource, used ONLY in log lines (the on-disk name is opaque, see file_id)
		[[nodiscard]] static std::string_view resource_label(hb::shared::net::cache_resource resource);
		// the opaque on-disk file name: a GUID-shaped value derived from the resource id, so the folder never
		// advertises which file holds what
		[[nodiscard]] static std::string file_id(hb::shared::net::cache_resource resource);
		// read a whole binary file; nullopt when it does not exist / cannot be read
		[[nodiscard]] static std::optional<std::vector<std::uint8_t>> read_file(const std::filesystem::path& path);
		// write a whole binary file (overwrite); returns false on any failure (logged by the caller)
		[[nodiscard]] static bool write_file(const std::filesystem::path& path, std::span<const std::uint8_t> bytes);

		// offerings and choices both sort by their authored sort_order
		template <typename row_type>
		[[nodiscard]] static bool by_sort_order(const row_type& a, const row_type& b)
		{
			return a.sort_order < b.sort_order;
		}

		static constexpr std::string_view cache_file_extension = ".bin";
		// file_id's seed, and the GUID layout (8-4-4-4-12 hex digits) its two 64-bit hashes are cut into
		static constexpr std::string_view file_id_seed = "hb.cache.resource.v1.";
		static constexpr std::string_view file_id_salt = ".salt";
		static constexpr int guid_first_shift = 32;
		static constexpr int guid_second_shift = 16;
		static constexpr int guid_fourth_shift = 48;
		static constexpr std::uint64_t guid_last_mask = 0xffffffffffffULL;

		inline static bool s_memory_only = false;
		bool m_memory_only = false; // s_memory_only as it stood at construction
		bool m_animation_rejected_logged = false; // a bad animation blob warns once
		std::filesystem::path m_directory;
		std::map<hb::shared::net::cache_resource, blob> m_blobs;
		content_localization m_localization;
		std::vector<hb::shared::net::archetype_preset> m_presets;
		std::unordered_map<std::uint16_t, hb::shared::net::item_cache_row> m_items;        // by item id
		std::uint32_t m_gold_item_id = 0; // the sole currency/gold row of m_items, 0 = none (HB-0468)
		std::vector<hb::shared::net::item_set_cache_row> m_item_sets; // sorted by set id (HB-0465)
		// by item_effects id - the rows an item's effect slots name, delivered in the same items blob
		std::unordered_map<std::uint16_t, hb::shared::net::item_effect_cache_row> m_item_effects;
		std::unordered_map<std::uint16_t, hb::shared::net::creature_cache_row> m_creatures; // by template id
		std::unordered_map<std::uint16_t, hb::shared::net::spell_cache_row> m_spells;       // by hb_world spell id
		// by hb_world status_effects id - the resolution table for entity_status_effects' bare integer
		std::unordered_map<std::uint16_t, hb::shared::net::status_effect_cache_row> m_status_effects;
		// by script_strings id - what a creature's subtitle lines and a script_text name (HB-0395)
		std::unordered_map<std::uint16_t, std::string> m_script_strings;
		chat_command_defs m_chat_commands; // in server order (HB-0478)
		std::vector<hb::shared::net::mastery_cache_row> m_masteries; // in roster order (HB-0489)
		std::vector<hb::shared::net::archetype_cache_row> m_archetypes; // in (sort_order, id) order (HB-0629)
		std::vector<hb::shared::net::recipe_cache_row> m_recipes; // in id order (HB-0661)
		std::vector<hb::shared::net::profession_cache_row> m_professions; // in id order (HB-0645)
		// NPC dialogue lookups: offerings under their creature id and choices under their node id (each sorted
		// by sort_order), greetings and nodes by their own id
		std::unordered_map<std::uint16_t, std::vector<hb::shared::net::npc_offering_row>> m_npc_offerings;
		std::unordered_map<std::uint32_t, hb::shared::net::npc_greeting_row> m_npc_greeting_by_id;
		std::unordered_map<std::uint32_t, hb::shared::net::npc_talk_node_row> m_talk_nodes;
		std::unordered_map<std::uint32_t, std::vector<hb::shared::net::npc_talk_choice_row>> m_talk_choices;
		// click-to-use object types by gameobject catalog id (hover cursor + walk-in range)
		std::unordered_map<std::uint32_t, hb::shared::net::gameobject_interaction_cache_row> m_gameobject_interactions;
		// object footprints by gameobject catalog id (click-to-move routes around them)
		std::unordered_map<std::uint32_t, std::vector<hb::shared::game::footprint_offset>> m_object_footprints;
		// gameobject catalog ids flagged no_see_through (HB-0655), from the same cache rows
		std::unordered_set<std::uint32_t> m_no_see_through_objects;
		// tile flags by the map's own hb_world id (HB-0757)
		std::unordered_map<std::uint32_t, std::vector<hb::shared::net::map_tile_flag_cache_row>> m_map_tile_flags;
		std::unordered_map<std::uint32_t, std::string> m_map_names; // map_roster: id -> raw internal name (HB-0794)
		std::uint64_t m_generation = 0; // bumped on each rebuild_views, the stamp generation_of reports
	};

} // namespace hb::client
