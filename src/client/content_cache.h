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
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace hb::client
{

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
		[[nodiscard]] const std::filesystem::path& directory() const { return m_directory; }
		// a cache file is `<hash:016x>` + this
		static constexpr std::string_view cache_file_extension = ".bin";
#ifdef DEF_CLAUDE_TESTING
		// HB-0796: the ledger check on a scratch folder (created and removed here); logs each check, true when all pass
		// (once per process; a random folder under `scratch_base`; skipped in memory-only mode)
		static bool self_test(const std::filesystem::path& scratch_base);
		// HB-0840: a cache that never touches the disk, for a self-test that feeds it built blobs through apply()
		[[nodiscard]] static std::unique_ptr<content_cache> in_memory_for_test();
#endif

		// which loading phase a ledger came from (HB-0796): the sweep waits for the world's, after a login ledger
		enum class ledger_phase : std::uint8_t
		{
			login,
			world,
		};

		// Checks a server ledger against what is held: a resource whose held bytes hash to the ledger's hash is kept,
		// else the file named by that hash is adopted from disk when its bytes hash to its name (a mismatched file is
		// deleted), else the resource is wanted. Returns the ONE cache_sync_request for everything wanted (hash 0, in
		// the ledger's served locale), or nullopt when nothing is. A world ledger also runs the sweep.
		[[nodiscard]] std::optional<hb::shared::net::cache_sync_request> reconcile(
			const hb::shared::net::cache_ledger& ledger, ledger_phase phase);

		// a handshake answer: stores every changed resource and rebuilds the views that read them; true if any changed
		// HB-0557: an over-cap resource arrives as ordered chunks, held in one buffer per resource until whole and
		// hash-checked; a refused chunk drops the buffer
		bool apply(const hb::shared::net::cache_sync_response& response);
		// frees every partial buffer (a new sync request, a disconnect)
		void clear_partial_transfers();
		// true while a chunked resource is part-received
		[[nodiscard]] bool has_partial_transfer(hb::shared::net::cache_resource resource) const
		{
			return m_pending.contains(resource);
		}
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
		// HB-0840: every cached affix, for the palette's --affix list
		[[nodiscard]] const std::unordered_map<std::uint16_t, hb::shared::net::affix_cache_row>& affixes() const
		{
			return m_affixes;
		}
		// THE gold item id found in the items cache (HB-0468); 0 when no row, or more than one, is gold
		[[nodiscard]] std::uint32_t gold_item_id() const { return m_gold_item_id; }
		// the configured item effect an item's slot names (HB-0388), or nullptr: an empty slot or a cache miss
		[[nodiscard]] const hb::shared::net::item_effect_cache_row* item_effect_of(std::uint16_t effect_id) const;
		// every item set (HB-0465); an item may sit in several, so a tooltip filters by membership
		[[nodiscard]] const std::vector<hb::shared::net::item_set_cache_row>& item_sets() const { return m_item_sets; }
		// HB-0843: the uniqueness group an id names (internal name, scope, max_count), or nullptr: id 0 or not delivered
		[[nodiscard]] const hb::shared::net::unique_group_cache_row* unique_group_of(std::uint16_t group_id) const;
		// the cached creature TEMPLATE for a template id (art display_id + internal name), or nullptr on a miss.
		[[nodiscard]] const hb::shared::net::creature_cache_row* creature_of(std::uint16_t creature_id) const;
		// HB-0857: the creature category an item effect names (kind 41) -> its raw internal name, or nullptr on a miss
		[[nodiscard]] const hb::shared::net::creature_category_cache_row* creature_category_of(std::uint16_t category_id) const;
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
		// HB-0840: an affix version by id (its attribute, version and effect rows), or nullptr: 0 (no affix), outside
		// the wire's u16, unknown, or not delivered
		[[nodiscard]] const hb::shared::net::affix_cache_row* affix_of(int affix_id) const;
		// decision #2: the attribute an affix version belongs to (its name key, kind, classes and tint), or nullptr
		// when not delivered
		[[nodiscard]] const hb::shared::net::affix_attribute_cache_row* affix_attribute_of(
			const hb::shared::net::affix_cache_row& affix) const;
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

		struct pending_resource
		{
			std::vector<std::uint8_t> bytes;
			std::uint32_t total_size = 0;
			std::uint64_t server_hash = 0;
		};
		// the entry's whole resource, or nullptr while chunks are still due or the stream was refused
		const std::vector<std::uint8_t>* accept_chunk(hb::shared::net::cache_resource resource,
		                                              const hb::shared::net::cache_sync_response::entry& entry);
		std::map<hb::shared::net::cache_resource, pending_resource> m_pending; // one partial buffer per resource

		// resource storage
		// store one resource's bytes (memory, and disk when `persist`) under their fnv1a `hash`; false, storing
		// nothing, when the bytes held already hash the same. The replaced bytes' file goes unless another held
		// resource shares its hash.
		bool store(hb::shared::net::cache_resource resource, std::vector<std::uint8_t> bytes, std::uint64_t hash,
		           bool persist = true);
		// the file for `hash` goes, unless a held resource still has that hash; no-op in memory-only mode
		void release_file(std::uint64_t hash);
		// loads `<hash>.bin` into `resource` when it exists and its bytes hash to its name; a file that does not is
		// deleted. True when the resource now holds `hash`.
		bool adopt_from_disk(hb::shared::net::cache_resource resource, std::uint64_t hash);
		// deletes every `*.bin` that is neither held nor named by a ledger seen this process (the old guid files);
		// only once a login ledger was also seen, so a direct-to-world session never sweeps. Returns files deleted.
		std::size_t sweep();
		// a file stem the cache itself writes: 16 hex digits, or the retired guid shape
		[[nodiscard]] static bool is_cache_file_stem(std::string_view stem);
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
		void rebuild_affixes();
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
		// the file holding bytes that hash to `hash`: `<hash:016x>.bin`
		[[nodiscard]] std::filesystem::path path_of(std::uint64_t hash) const;

		// resource identity and disk I/O
		// the per-locale key -> text slices (net::is_localized_cache_resource, protocol.h) merged into one
		// table; script_strings is per locale too but keyed by id, so it is not one of them
		[[nodiscard]] static bool is_key_text_slice(hb::shared::net::cache_resource resource);
		// a human-readable label for a resource, used ONLY in log lines (the on-disk name is its content hash)
		[[nodiscard]] static std::string_view resource_label(hb::shared::net::cache_resource resource);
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

		static constexpr std::size_t hash_digits = 16; // a u64 as hex
		static constexpr std::size_t legacy_guid_length = 36; // 8-4-4-4-12 hex digits and four dashes
		static constexpr std::array<std::size_t, 4> legacy_guid_dashes{8, 13, 18, 23}; // where those dashes sit

		inline static bool s_memory_only = false;
		bool m_memory_only = false; // s_memory_only as it stood at construction
		bool m_login_ledger_seen = false; // the sweep runs only after a login ledger AND a world ledger
		// every ledger hash seen this process: the sweep keeps these files
		std::unordered_set<std::uint64_t> m_ledger_hashes;
		// resources whose served bytes did not hash to the server's claim, by the claimed hash: not re-fetched while
		// the ledger keeps naming that hash
		std::map<hb::shared::net::cache_resource, std::uint64_t> m_unmatched;
		bool m_animation_rejected_logged = false; // a bad animation blob warns once
		std::filesystem::path m_directory;
		std::map<hb::shared::net::cache_resource, blob> m_blobs;
		content_localization m_localization;
		std::vector<hb::shared::net::archetype_preset> m_presets;
		std::unordered_map<std::uint16_t, hb::shared::net::item_cache_row> m_items;        // by item id
		std::uint32_t m_gold_item_id = 0; // the sole currency/gold row of m_items, 0 = none (HB-0468)
		std::vector<hb::shared::net::item_set_cache_row> m_item_sets; // sorted by set id (HB-0465)
		std::vector<hb::shared::net::unique_group_cache_row> m_unique_groups; // sorted by id (HB-0843)
		// by item_effects id - the rows an item's effect slots name, delivered in the same items blob
		std::unordered_map<std::uint16_t, hb::shared::net::item_effect_cache_row> m_item_effects;
		std::unordered_map<std::uint16_t, hb::shared::net::creature_cache_row> m_creatures; // by template id
		std::unordered_map<std::uint16_t, hb::shared::net::creature_category_cache_row> m_creature_categories; // by category id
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
		std::unordered_map<std::uint16_t, hb::shared::net::affix_cache_row> m_affixes; // by affixes.id (HB-0840)
		// by affix_attributes.id (decision #2)
		std::unordered_map<std::uint16_t, hb::shared::net::affix_attribute_cache_row> m_affix_attributes;
		std::uint64_t m_generation = 0; // bumped on each rebuild_views, the stamp generation_of reports
	};

} // namespace hb::client
