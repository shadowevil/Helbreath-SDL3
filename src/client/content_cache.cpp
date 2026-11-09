#include "content_cache.h"

#include "appearance_colors.h"

#include "shared/game/affix.h" // no_affix, affix_id_max: affix_of's range
#include "shared/game/animation_table.h"
#include "shared/game/item.h"
#include "shared/util/hash.h"
#include "shared/util/log.h"
#include "shared/util/self_test.h"

#include <algorithm>
#include <array>
#include <format>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <optional>
#include <random>
#include <string>
#include <system_error>
#include <utility>

namespace hb::client
{
	namespace net = hb::shared::net;

	void content_localization::reset(std::vector<hb::shared::net::localization_row> rows)
	{
		m_text.clear();
		m_text.reserve(rows.size());
		for (hb::shared::net::localization_row& row : rows)
		{
			m_text.insert_or_assign(std::move(row.key), std::move(row.text));
		}
	}

	std::string content_localization::resolve(const std::string& key, std::string_view fallback) const
	{
		const auto found = m_text.find(key);
		return found != m_text.end() ? found->second : std::string(fallback);
	}

	bool content_localization::has(const std::string& key) const
	{
		return m_text.find(key) != m_text.end();
	}

	content_cache::content_cache(std::filesystem::path directory)
		: m_memory_only(s_memory_only), m_directory(std::move(directory))
	{
		if (m_memory_only)
		{
			return; // no directory is made: nothing of this cache touches the disk
		}
		std::error_code ec;
		std::filesystem::create_directories(m_directory, ec);
		if (ec)
		{
			hb::log::warning("cache: could not create cache directory '{}' ({}) - cache disabled this session",
			                 m_directory.string(), ec.message());
		}
	}

	std::filesystem::path content_cache::path_of(std::uint64_t hash) const
	{
		return m_directory / (std::format("{:016x}", hash) + std::string(cache_file_extension));
	}

	bool content_cache::is_key_text_slice(net::cache_resource resource)
	{
		// the protocol's own list: the id bands ran out, so structure resources (masteries = 21) now sit above them
		return net::is_localized_cache_resource(resource) && resource != net::cache_resource::script_strings;
	}

	std::string_view content_cache::resource_label(net::cache_resource resource)
	{
		switch (resource)
		{
		case net::cache_resource::archetype_presets:
			return "archetype_presets";
		case net::cache_resource::items:
			return "items";
		case net::cache_resource::creatures:
			return "creatures";
		case net::cache_resource::npc_dialogue:
			return "npc_dialogue";
		case net::cache_resource::spells:
			return "spells";
		case net::cache_resource::status_effects:
			return "status_effects";
		case net::cache_resource::object_footprints:
			return "object_footprints";
		case net::cache_resource::map_tile_flags:
			return "map_tile_flags";
		case net::cache_resource::map_roster:
			return "map_roster";
		case net::cache_resource::gameobject_interactions:
			return "gameobject_interactions";
		case net::cache_resource::loc_archetype:
			return "loc_archetype";
		case net::cache_resource::loc_item:
			return "loc_item";
		case net::cache_resource::loc_effect:
			return "loc_effect";
		case net::cache_resource::loc_map:
			return "loc_map";
		case net::cache_resource::loc_creature:
			return "loc_creature";
		case net::cache_resource::loc_dialogue:
			return "loc_dialogue";
		case net::cache_resource::loc_spell:
			return "loc_spell";
		case net::cache_resource::loc_status:
			return "loc_status";
		case net::cache_resource::script_strings:
			return "script_strings";
		case net::cache_resource::chat_commands:
			return "chat_commands";
		case net::cache_resource::loc_chat_command:
			return "loc_chat_command";
		case net::cache_resource::appearance_colors:
			return "appearance_colors";
		case net::cache_resource::masteries:
			return "masteries";
		case net::cache_resource::animation:
			return "animation";
		case net::cache_resource::loc_mastery:
			return "loc_mastery";
		case net::cache_resource::archetypes:
			return "archetypes";
		case net::cache_resource::professions:
			return "professions";
		case net::cache_resource::loc_profession:
			return "loc_profession";
		case net::cache_resource::recipes:
			return "recipes";
		case net::cache_resource::loc_other:
			return "loc_other";
		case net::cache_resource::affixes:
			return "affixes";
		case net::cache_resource::loc_affix:
			return "loc_affix";
		default:
			return "unknown";
		}
	}

	std::optional<std::vector<std::uint8_t>> content_cache::read_file(const std::filesystem::path& path)
	{
		std::ifstream stream(path, std::ios::binary);
		if (!stream)
		{
			return std::nullopt;
		}
		return std::vector<std::uint8_t>((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
	}

	bool content_cache::write_file(const std::filesystem::path& path, std::span<const std::uint8_t> bytes)
	{
		std::ofstream stream(path, std::ios::binary | std::ios::trunc);
		if (!stream)
		{
			return false;
		}
		stream.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
		// flush now, so a disk-full failure shows in good() rather than being masked in the destructor
		stream.flush();
		return stream.good();
	}

	bool content_cache::store(net::cache_resource resource, std::vector<std::uint8_t> bytes, std::uint64_t hash,
	                          bool persist)
	{
		const auto held = m_blobs.find(resource);
		if (held != m_blobs.end() && held->second.hash == hash)
		{
			return false; // the same bytes again: nothing to write and no view to rebuild
		}
		if (persist && !m_memory_only && !write_file(path_of(hash), bytes))
		{
			hb::log::warning("cache: failed to write '{}' - it will re-fetch next session", resource_label(resource));
		}
		const bool replaced = held != m_blobs.end();
		const std::uint64_t old_hash = replaced ? held->second.hash : 0;
		m_blobs[resource] = blob{std::move(bytes), hash, 0};
		if (replaced)
		{
			release_file(old_hash); // after the swap, so a resource sharing the old hash is seen as holding it
		}
		return true;
	}

	void content_cache::release_file(std::uint64_t hash)
	{
		if (m_memory_only)
		{
			return;
		}
		const bool still_held = std::ranges::any_of(
			m_blobs, [hash](const auto& entry) { return entry.second.hash == hash; });
		if (still_held || m_ledger_hashes.contains(hash))
		{
			return; // held, or named by a ledger this process saw (the other phase's copy): the next session needs it
		}
		std::error_code ec;
		std::filesystem::remove(path_of(hash), ec);
	}

	bool content_cache::adopt_from_disk(net::cache_resource resource, std::uint64_t hash)
	{
		if (m_memory_only)
		{
			return false; // no disk reads
		}
		std::optional<std::vector<std::uint8_t>> bytes = read_file(path_of(hash));
		if (!bytes.has_value())
		{
			return false;
		}
		if (hb::shared::util::fnv1a_64(*bytes) != hash)
		{
			hb::log::warning("cache: file '{:016x}' does not hash to its name - deleted, re-fetching '{}'", hash,
			                 resource_label(resource));
			std::error_code ec;
			std::filesystem::remove(path_of(hash), ec);
			return false;
		}
		store(resource, std::move(*bytes), hash, false);
		return true;
	}

	bool content_cache::is_cache_file_stem(std::string_view stem)
	{
		const auto is_hex = [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); };
		if (stem.size() == hash_digits)
		{
			return std::ranges::all_of(stem, is_hex);
		}
		// the retired guid names (8-4-4-4-12 hex digits) are ours too: the sweep removes them
		if (stem.size() != legacy_guid_length)
		{
			return false;
		}
		for (std::size_t i = 0; i < stem.size(); ++i)
		{
			const bool dash_slot = std::ranges::find(legacy_guid_dashes, i) != legacy_guid_dashes.end();
			if (dash_slot ? stem[i] != '-' : !is_hex(stem[i]))
			{
				return false;
			}
		}
		return true;
	}

	std::size_t content_cache::sweep()
	{
		if (m_memory_only || !m_login_ledger_seen)
		{
			return 0;
		}
		std::unordered_set<std::string> keep;
		for (const std::uint64_t hash : m_ledger_hashes)
		{
			keep.insert(std::format("{:016x}", hash));
		}
		for (const auto& [resource, held] : m_blobs)
		{
			keep.insert(std::format("{:016x}", held.hash));
		}
		std::error_code ec;
		std::vector<std::filesystem::path> doomed;
		std::filesystem::directory_iterator it(m_directory, ec);
		const std::filesystem::directory_iterator end;
		while (!ec && it != end)
		{
			const std::filesystem::path path = it->path();
			constexpr wchar_t ascii_end = 0x80; // cache names are ASCII; anything else is never ours

			// wstring never throws on a name the ANSI codepage cannot hold, unlike string(); a non-ASCII stem stays
			// empty and so never matches
			const std::wstring wide_stem = path.stem().wstring();
			std::string stem;
			if (std::ranges::all_of(wide_stem, [](wchar_t c) { return c < ascii_end; }))
			{
				std::ranges::transform(wide_stem, std::back_inserter(stem), [](wchar_t c) { return static_cast<char>(c); });
			}
			if (it->is_regular_file(ec) && path.extension() == cache_file_extension && is_cache_file_stem(stem) &&
			    !keep.contains(stem))
			{
				doomed.push_back(path);
			}
			it.increment(ec);
		}
		for (const std::filesystem::path& path : doomed)
		{
			std::filesystem::remove(path, ec);
		}
		if (!doomed.empty())
		{
			hb::log::info("cache: swept {} stale file(s) from '{}'", doomed.size(), m_directory.string());
		}
		return doomed.size();
	}

	std::optional<net::cache_sync_request> content_cache::reconcile(const net::cache_ledger& ledger,
	                                                                ledger_phase phase)
	{
		net::cache_sync_request request;
		request.locale = ledger.locale;
		std::vector<net::cache_resource> adopted;
		for (const net::cache_ledger::entry& listed : ledger.resources)
		{
			const net::cache_resource resource = static_cast<net::cache_resource>(listed.resource);
			m_ledger_hashes.insert(listed.hash);
			m_pending.erase(resource); // this ledger supersedes a partial copy of the resource
			const auto held = m_blobs.find(resource);
			if (held != m_blobs.end() && held->second.hash == listed.hash)
			{
				continue; // the bytes held are what the server serves
			}
			const auto unmatched = m_unmatched.find(resource);
			if (unmatched != m_unmatched.end() && unmatched->second == listed.hash)
			{
				continue; // the server's own hash disagreed with its bytes: asking again would loop
			}
			if (adopt_from_disk(resource, listed.hash))
			{
				adopted.push_back(resource);
				continue;
			}
			net::cache_sync_request::entry wanted;
			wanted.resource = listed.resource;
			wanted.client_hash = 0; // 0 never matches: the bytes always come back
			request.resources.push_back(wanted);
		}
		rebuild_views(adopted);
		if (phase == ledger_phase::login)
		{
			m_login_ledger_seen = true;
		}
		else
		{
			sweep();
		}
		if (request.resources.empty())
		{
			return std::nullopt;
		}
		return request;
	}

	const std::vector<std::uint8_t>* content_cache::accept_chunk(net::cache_resource resource,
	                                                              const net::cache_sync_response::entry& entry)
	{
		// total_size 0 means "this entry is the whole resource" (the serializer's own rule)
		if (entry.chunk_offset == 0 && (entry.total_size == 0 || entry.bytes.size() == entry.total_size))
		{
			m_pending.erase(resource); // a whole resource supersedes any partial one
			return &entry.bytes;
		}
		if (entry.chunk_offset == 0)
		{
			pending_resource started;
			started.total_size = entry.total_size;
			started.server_hash = entry.server_hash;
			started.bytes.reserve(entry.total_size); // total_size is capped by the parser (max_cache_resource_bytes)
			m_pending.insert_or_assign(resource, std::move(started));
		}
		const auto found = m_pending.find(resource);
		if (found == m_pending.end())
		{
			hb::log::warning("cache: '{}' chunk at {} has no stream open - refused", resource_label(resource),
			                 entry.chunk_offset);
			return nullptr;
		}
		pending_resource& partial = found->second;
		const bool in_order = entry.chunk_offset == partial.bytes.size();
		const bool same_stream = entry.total_size == partial.total_size && entry.server_hash == partial.server_hash;
		const bool fits = entry.bytes.size() <= partial.total_size - partial.bytes.size();
		if (!in_order || !same_stream || !fits)
		{
			hb::log::warning("cache: '{}' chunk at {} refused (held {} of {}) - partial copy dropped",
			                 resource_label(resource), entry.chunk_offset, partial.bytes.size(), partial.total_size);
			m_pending.erase(found);
			return nullptr;
		}
		partial.bytes.insert(partial.bytes.end(), entry.bytes.begin(), entry.bytes.end());
		if (partial.bytes.size() < partial.total_size)
		{
			return nullptr; // more chunks to come
		}
		return &partial.bytes;
	}

	void content_cache::clear_partial_transfers()
	{
		m_pending.clear();
	}

	bool content_cache::apply(const net::cache_sync_response& response)
	{
		std::vector<net::cache_resource> changed;
		for (const net::cache_sync_response::entry& entry : response.resources)
		{
			if (!entry.changed)
			{
				continue; // the client's copy is already current
			}
			const net::cache_resource resource = static_cast<net::cache_resource>(entry.resource);
			const std::vector<std::uint8_t>* whole = accept_chunk(resource, entry);
			if (whole == nullptr)
			{
				continue; // a partial resource, or a refused stream
			}
			const std::uint64_t hash = hb::shared::util::fnv1a_64(*whole);
			if (hash != entry.server_hash && whole != &entry.bytes)
			{
				// a reassembled resource that fails its hash is discarded whole; the old copy stays
				hb::log::warning("cache: reassembled '{}' hashes {:016x} but the server claimed {:016x} - discarded",
				                 resource_label(resource), hash, entry.server_hash);
				m_unmatched[resource] = entry.server_hash;
				m_pending.erase(resource);
				continue;
			}
			if (hash != entry.server_hash)
			{
				// the file is named by the hash computed here; the claimed hash is not asked for again this session
				hb::log::warning("cache: '{}' hashes {:016x} but the server claimed {:016x}", resource_label(resource),
				                 hash, entry.server_hash);
				m_unmatched[resource] = entry.server_hash;
			}
			const std::size_t whole_size = whole->size();
			const bool stored = store(resource, *whole, hash);
			m_pending.erase(resource); // the assembled copy is held now (or was a duplicate): free the buffer
			if (!stored)
			{
				continue;
			}
			changed.push_back(resource);
			hb::log::info("cache: refreshed '{}' ({} byte(s), hash {:016x})", resource_label(resource),
			              whole_size, hash);
		}
		rebuild_views(changed);
		return !changed.empty();
	}

	bool content_cache::apply(const net::cache_update& update)
	{
		const net::cache_resource resource = static_cast<net::cache_resource>(update.resource);
		const std::uint64_t hash = hb::shared::util::fnv1a_64(update.bytes);
		if (hash != update.server_hash)
		{
			// the bytes are kept (they are what arrived), named by their own hash; the claim is not asked for again
			hb::log::warning("cache: pushed '{}' hashes {:016x} but the server sent {:016x}", resource_label(resource),
			                 hash, update.server_hash);
			m_unmatched[resource] = update.server_hash;
		}
		if (!store(resource, update.bytes, hash))
		{
			return false;
		}
		const std::array<net::cache_resource, 1> changed{resource};
		rebuild_views(changed);
		return true;
	}

	void content_cache::rebuild_views(std::span<const net::cache_resource> changed)
	{
		if (changed.empty())
		{
			return;
		}
		++m_generation; // the stamp generation_of reports for every resource below
		bool localization_changed = false;
		for (const net::cache_resource resource : changed)
		{
			m_blobs[resource].changed_at = m_generation;
			if (is_key_text_slice(resource))
			{
				localization_changed = true; // merged once below, however many slices changed
				continue;
			}
			rebuild_view(resource);
		}
		if (localization_changed)
		{
			rebuild_localization();
		}
	}

	void content_cache::rebuild_view(net::cache_resource resource)
	{
		switch (resource)
		{
		case net::cache_resource::archetype_presets:
			rebuild_presets();
			break;
		case net::cache_resource::items:
			rebuild_items();
			break;
		case net::cache_resource::creatures:
			rebuild_creatures();
			break;
		case net::cache_resource::spells:
			rebuild_spells();
			break;
		case net::cache_resource::status_effects:
			rebuild_status_effects();
			break;
		case net::cache_resource::script_strings:
			rebuild_script_strings();
			break;
		case net::cache_resource::gameobject_interactions:
			rebuild_gameobject_interactions();
			break;
		case net::cache_resource::object_footprints:
			rebuild_object_footprints();
			break;
		case net::cache_resource::map_tile_flags:
			rebuild_map_tile_flags();
			break;
		case net::cache_resource::map_roster:
			rebuild_map_roster();
			break;
		case net::cache_resource::affixes:
			rebuild_affixes();
			break;
		case net::cache_resource::appearance_colors:
			rebuild_appearance_colors();
			break;
		case net::cache_resource::animation:
			rebuild_animation();
			break;
		case net::cache_resource::npc_dialogue:
			rebuild_npc_dialogue();
			break;
		case net::cache_resource::chat_commands:
			rebuild_chat_commands();
			break;
		case net::cache_resource::masteries:
			rebuild_masteries();
			break;
		case net::cache_resource::archetypes:
			rebuild_archetypes();
			break;
		case net::cache_resource::professions:
			rebuild_professions();
			break;
		case net::cache_resource::recipes:
			rebuild_recipes();
			break;
		default:
			break; // a localization slice (merged by rebuild_localization) or a resource with no view
		}
	}

	const std::vector<std::uint8_t>* content_cache::bytes_of(net::cache_resource resource) const
	{
		const auto found = m_blobs.find(resource);
		return found != m_blobs.end() ? &found->second.bytes : nullptr;
	}

	void content_cache::rebuild_localization()
	{
		// merge every loc_* resource's rows into one localization table
		std::vector<net::localization_row> rows;
		for (const auto& [resource, held] : m_blobs)
		{
			if (!is_key_text_slice(resource))
			{
				continue;
			}
			std::vector<net::localization_row> parsed = net::parse_localization_blob(held.bytes);
			rows.insert(rows.end(), std::make_move_iterator(parsed.begin()), std::make_move_iterator(parsed.end()));
		}
		m_localization.reset(std::move(rows));
	}

	void content_cache::rebuild_presets()
	{
		// the archetype presets (structure resource)
		m_presets.clear();
		if (const std::vector<std::uint8_t>* bytes = bytes_of(net::cache_resource::archetype_presets))
		{
			m_presets = net::parse_archetype_blob(*bytes);
		}
	}

	void content_cache::rebuild_items()
	{
		// the item definitions, keyed by item id (the client resolves an owned/ground item from its item_id), and the
		// item effects their slots name, by effect id - one blob, so a slot never names an effect it lacks
		m_items.clear();
		m_item_effects.clear();
		m_item_sets.clear();
		m_unique_groups.clear();
		m_gold_item_id = 0;
		const std::vector<std::uint8_t>* bytes = bytes_of(net::cache_resource::items);
		if (bytes == nullptr)
		{
			return;
		}
		net::item_catalog_cache catalog = net::parse_items_blob(*bytes);
		for (const net::item_effect_cache_row& effect : catalog.effects)
		{
			m_item_effects.emplace(effect.id, effect);
		}
		hb::shared::game::gold_item_finder gold_finder;
		for (net::item_cache_row& row : catalog.items)
		{
			gold_finder.add(row.id, row.item_type, row.item_sub_type);
			const std::uint16_t id = row.id;
			m_items.emplace(id, std::move(row));
		}
		if (const std::optional<int> gold = gold_finder.unique(); gold.has_value())
		{
			m_gold_item_id = static_cast<std::uint32_t>(*gold);
		}
		else if (!m_items.empty()) // an empty catalog (a stale blob before the server refresh) is not a data fault
		{
			hb::log::error("items cache: {} gold currency rows (exactly one required); gold prices draw no coin",
			               gold_finder.count());
		}
		m_item_sets = std::move(catalog.sets);
		m_unique_groups = std::move(catalog.unique_groups);
	}

	const hb::shared::net::unique_group_cache_row* content_cache::unique_group_of(std::uint16_t group_id) const
	{
		const auto found = std::lower_bound(m_unique_groups.begin(), m_unique_groups.end(), group_id,
		                                    [](const hb::shared::net::unique_group_cache_row& row, std::uint16_t id)
		                                    { return row.id < id; });
		return found != m_unique_groups.end() && found->id == group_id ? &*found : nullptr;
	}

	void content_cache::rebuild_creatures()
	{
		// the creature templates, keyed by template id (the client resolves a streamed creature from its id)
		m_creatures.clear();
		m_creature_categories.clear();
		const std::vector<std::uint8_t>* bytes = bytes_of(net::cache_resource::creatures);
		if (bytes == nullptr)
		{
			return;
		}
		for (net::creature_category_cache_row& category : net::parse_creature_categories_blob(*bytes))
		{
			const std::uint16_t category_id = category.id;
			m_creature_categories.emplace(category_id, std::move(category));
		}
		for (net::creature_cache_row& row : net::parse_creatures_blob(*bytes))
		{
			const std::uint16_t id = row.id;
			m_creatures.emplace(id, std::move(row));
		}
	}

	void content_cache::rebuild_spells()
	{
		// the spell definitions, keyed by hb_world spell id (the wire carries the id and nothing else)
		m_spells.clear();
		const std::vector<std::uint8_t>* bytes = bytes_of(net::cache_resource::spells);
		if (bytes == nullptr)
		{
			return;
		}
		for (net::spell_cache_row& row : net::parse_spells_blob(*bytes))
		{
			const std::uint16_t id = row.id;
			m_spells.emplace(id, std::move(row));
		}
	}

	void content_cache::rebuild_status_effects()
	{
		// the status catalog, keyed by hb_world status_effects id: the only way to name, tint or aura a status (4.39)
		m_status_effects.clear();
		const std::vector<std::uint8_t>* bytes = bytes_of(net::cache_resource::status_effects);
		if (bytes == nullptr)
		{
			return;
		}
		for (net::status_effect_cache_row& row : net::parse_status_effects_blob(*bytes))
		{
			const std::uint16_t id = row.id;
			m_status_effects.emplace(id, std::move(row));
		}
	}

	void content_cache::rebuild_chat_commands()
	{
		// the typeable commands for this session's role; an empty blob leaves "/" with nothing to resolve
		m_chat_commands.clear();
		const std::vector<std::uint8_t>* bytes = bytes_of(net::cache_resource::chat_commands);
		if (bytes == nullptr)
		{
			return;
		}
		if (auto parsed = hb::shared::game::parse_chat_commands_blob(*bytes))
		{
			m_chat_commands = std::move(*parsed);
		}
	}

	void content_cache::rebuild_masteries()
	{
		// the mastery roster with its rank bonuses (HB-0489); the Skills and Mastery window reads it whole
		m_masteries.clear();
		if (const std::vector<std::uint8_t>* bytes = bytes_of(net::cache_resource::masteries))
		{
			m_masteries = net::parse_masteries_blob(*bytes);
		}
	}

	void content_cache::rebuild_archetypes()
	{
		// the paths with their starter items and spells (HB-0629); the path dialog reads them whole
		m_archetypes.clear();
		if (const std::vector<std::uint8_t>* bytes = bytes_of(net::cache_resource::archetypes))
		{
			m_archetypes = net::parse_archetypes_blob(*bytes);
		}
	}

	const net::archetype_cache_row* content_cache::archetype_of(std::uint8_t archetype_id) const
	{
		const auto found = std::ranges::find_if(m_archetypes, [archetype_id](const net::archetype_cache_row& row)
		                                        { return row.id == archetype_id; });
		return found != m_archetypes.end() ? &*found : nullptr;
	}

	void content_cache::rebuild_professions()
	{
		// the profession roster (HB-0645); the Professions tab and the trainer offering read it
		m_professions.clear();
		if (const std::vector<std::uint8_t>* bytes = bytes_of(net::cache_resource::professions))
		{
			m_professions = net::parse_professions_blob(*bytes);
		}
	}

	void content_cache::rebuild_recipes()
	{
		// the recipes (HB-0661); the cooking station window reads them
		m_recipes.clear();
		if (const std::vector<std::uint8_t>* bytes = bytes_of(net::cache_resource::recipes))
		{
			m_recipes = net::parse_recipes_blob(*bytes);
		}
	}

	const net::recipe_cache_row* content_cache::recipe_of(std::uint32_t recipe_id) const
	{
		const auto found = std::ranges::find_if(m_recipes, [recipe_id](const net::recipe_cache_row& row)
		                                        { return row.id == recipe_id; });
		return found != m_recipes.end() ? &*found : nullptr;
	}

	std::uint16_t content_cache::station_profession(std::uint8_t station_type) const
	{
		const auto found = std::ranges::find_if(m_recipes, [station_type](const net::recipe_cache_row& row)
		                                        { return row.station_type == station_type; });
		return found != m_recipes.end() ? found->profession_id : std::uint16_t{0};
	}

	const net::profession_cache_row* content_cache::profession_of(std::uint16_t profession_id) const
	{
		const auto found = std::ranges::find_if(m_professions, [profession_id](const net::profession_cache_row& row)
		                                        { return row.id == profession_id; });
		return found != m_professions.end() ? &*found : nullptr;
	}

	std::string content_cache::profession_name(std::uint16_t profession_id) const
	{
		constexpr std::string_view profession_namespace = "profession";
		constexpr std::string_view name_field = "name";
		const net::profession_cache_row* row = profession_of(profession_id);
		if (row == nullptr)
		{
			return std::to_string(profession_id); // raw until the roster is delivered
		}
		return m_localization.resolve(profession_namespace, row->internal_name, name_field, row->internal_name);
	}

	std::string content_cache::profession_description(std::uint16_t profession_id) const
	{
		constexpr std::string_view profession_namespace = "profession";
		constexpr std::string_view description_field = "description";
		const net::profession_cache_row* row = profession_of(profession_id);
		if (row == nullptr)
		{
			return {};
		}
		return m_localization.resolve(profession_namespace, row->internal_name, description_field, {});
	}

	void content_cache::rebuild_script_strings()
	{
		// the script strings, keyed by their server-assigned id (HB-0395): a subtitle line or script_text names one
		m_script_strings.clear();
		const std::vector<std::uint8_t>* bytes = bytes_of(net::cache_resource::script_strings);
		if (bytes == nullptr)
		{
			return;
		}
		for (net::script_string_row& row : net::parse_script_strings_blob(*bytes))
		{
			const std::uint16_t id = row.id;
			m_script_strings.insert_or_assign(id, std::move(row.text));
		}
	}

	void content_cache::rebuild_gameobject_interactions()
	{
		// the click-to-use object types, keyed by gameobject catalog id (object_appeared.gameobject_id)
		m_gameobject_interactions.clear();
		const std::vector<std::uint8_t>* bytes = bytes_of(net::cache_resource::gameobject_interactions);
		if (bytes == nullptr)
		{
			return;
		}
		for (const net::gameobject_interaction_cache_row& row : net::parse_gameobject_interactions_blob(*bytes))
		{
			m_gameobject_interactions.emplace(row.gameobject_id, row);
		}
	}

	void content_cache::rebuild_appearance_colors()
	{
		// the palette every appearance tint resolves through (HB-0442); empty bytes leave it untinted
		const std::vector<std::uint8_t>* bytes = bytes_of(net::cache_resource::appearance_colors);
		appearance::set_palette(bytes != nullptr ? net::parse_appearance_colors_blob(*bytes)
		                                         : std::vector<net::appearance_color_cache_row>{});
	}

	void content_cache::rebuild_animation()
	{
		// the animation timings + hair roster (HB-0544); a missing or bad blob keeps the table already in force
		const std::vector<std::uint8_t>* bytes = bytes_of(net::cache_resource::animation);
		if (bytes == nullptr)
		{
			return;
		}
		const std::optional<hb::shared::game::animation_table> table = net::parse_animation_blob(*bytes);
		if (table.has_value() && hb::shared::game::set_animations(*table))
		{
			return;
		}
		if (!m_animation_rejected_logged)
		{
			hb::log::warning("cache: the animation blob ({} byte(s)) is not a valid table; keeping the previous one",
			                 bytes->size());
			m_animation_rejected_logged = true;
		}
	}

	void content_cache::rebuild_object_footprints()
	{
		// the object footprints, keyed by gameobject catalog id: the tiles a placement of that type blocks
		m_object_footprints.clear();
		m_no_see_through_objects.clear();
		const std::vector<std::uint8_t>* bytes = bytes_of(net::cache_resource::object_footprints);
		if (bytes == nullptr)
		{
			return;
		}
		for (net::object_footprint_cache_row& row : net::parse_object_footprints_blob(*bytes))
		{
			const std::uint32_t id = row.gameobject_id;
			if (row.no_see_through != 0)
			{
				m_no_see_through_objects.insert(id);
			}
			m_object_footprints.insert_or_assign(id, std::move(row.tiles));
		}
	}

	void content_cache::rebuild_map_tile_flags()
	{
		m_map_tile_flags.clear();
		const std::vector<std::uint8_t>* bytes = bytes_of(net::cache_resource::map_tile_flags);
		if (bytes == nullptr)
		{
			return;
		}
		std::optional<std::vector<net::map_tile_flags_cache_map>> maps = net::parse_map_tile_flags_blob(*bytes);
		if (!maps.has_value())
		{
			hb::log::warning("cache: the map_tile_flags blob ({} byte(s)) is not valid; no tile flags", bytes->size());
			return;
		}
		for (net::map_tile_flags_cache_map& map : *maps)
		{
			m_map_tile_flags.insert_or_assign(map.map_id, std::move(map.rows));
		}
	}

	void content_cache::rebuild_map_roster()
	{
		m_map_names.clear();
		const std::vector<std::uint8_t>* bytes = bytes_of(net::cache_resource::map_roster);
		if (bytes == nullptr)
		{
			return;
		}
		// a corrupt blob parses as no rows: the Travel rows then show their ids
		for (net::map_roster_cache_row& row : net::parse_map_roster_blob(*bytes))
		{
			m_map_names.insert_or_assign(row.map_id, std::move(row.map_name));
		}
	}

	const std::string* content_cache::map_name_of(std::uint32_t map_id) const
	{
		const auto found = m_map_names.find(map_id);
		return found != m_map_names.end() ? &found->second : nullptr;
	}

	void content_cache::rebuild_affixes()
	{
		m_affixes.clear();
		m_affix_attributes.clear();
		const std::vector<std::uint8_t>* bytes = bytes_of(net::cache_resource::affixes);
		if (bytes == nullptr)
		{
			return;
		}
		// a corrupt blob parses as no rows: affixed copies then show their base names until the next fetch
		net::affix_catalog_cache catalog = net::parse_affixes_blob(*bytes);
		for (net::affix_attribute_cache_row& row : catalog.attributes)
		{
			const std::uint16_t id = row.id;
			m_affix_attributes.insert_or_assign(id, std::move(row));
		}
		for (net::affix_cache_row& row : catalog.affixes)
		{
			const std::uint16_t id = row.id;
			m_affixes.insert_or_assign(id, std::move(row));
		}
	}

	const hb::shared::net::affix_attribute_cache_row* content_cache::affix_attribute_of(
		const hb::shared::net::affix_cache_row& affix) const
	{
		const auto found = m_affix_attributes.find(affix.attribute_id);
		return found != m_affix_attributes.end() ? &found->second : nullptr;
	}

	const hb::shared::net::affix_cache_row* content_cache::affix_of(int affix_id) const
	{
		if (affix_id <= hb::shared::game::no_affix || affix_id > hb::shared::game::affix_id_max)
		{
			return nullptr;
		}
		const auto found = m_affixes.find(static_cast<std::uint16_t>(affix_id));
		return found != m_affixes.end() ? &found->second : nullptr;
	}

	void content_cache::rebuild_npc_dialogue()
	{
		// the NPC dialogue views; offerings and choices re-sort from id order to their authored sort_order
		m_npc_offerings.clear();
		m_npc_greeting_by_id.clear();
		m_talk_nodes.clear();
		m_talk_choices.clear();
		const std::vector<std::uint8_t>* bytes = bytes_of(net::cache_resource::npc_dialogue);
		if (bytes == nullptr)
		{
			return;
		}
		net::npc_dialogue_cache parsed = net::parse_npc_dialogue_blob(*bytes);
		for (net::npc_offering_row& row : parsed.offerings)
		{
			m_npc_offerings[row.creature_id].push_back(row);
		}
		for (auto& [creature_id, offerings] : m_npc_offerings)
		{
			std::sort(offerings.begin(), offerings.end(), by_sort_order<net::npc_offering_row>);
		}
		for (net::npc_greeting_row& row : parsed.greetings)
		{
			m_npc_greeting_by_id.emplace(row.id, std::move(row));
		}
		for (net::npc_talk_node_row& row : parsed.nodes)
		{
			const std::uint32_t id = row.id;
			m_talk_nodes.emplace(id, std::move(row));
		}
		for (net::npc_talk_choice_row& row : parsed.choices)
		{
			m_talk_choices[row.node_id].push_back(std::move(row));
		}
		for (auto& [node_id, choices] : m_talk_choices)
		{
			std::sort(choices.begin(), choices.end(), by_sort_order<net::npc_talk_choice_row>);
		}
	}

	std::uint64_t content_cache::generation_of(std::initializer_list<net::cache_resource> resources) const
	{
		std::uint64_t newest = 0;
		for (const net::cache_resource resource : resources)
		{
			const auto found = m_blobs.find(resource);
			if (found != m_blobs.end())
			{
				newest = std::max(newest, found->second.changed_at);
			}
		}
		return newest;
	}

	const hb::shared::net::item_cache_row* content_cache::item_of(std::uint16_t item_id) const
	{
		const auto found = m_items.find(item_id);
		return found != m_items.end() ? &found->second : nullptr;
	}

	const hb::shared::net::creature_category_cache_row* content_cache::creature_category_of(std::uint16_t category_id) const
	{
		const auto found = m_creature_categories.find(category_id);
		return found != m_creature_categories.end() ? &found->second : nullptr;
	}

	const hb::shared::net::item_effect_cache_row* content_cache::item_effect_of(std::uint16_t effect_id) const
	{
		const auto found = m_item_effects.find(effect_id);
		return found != m_item_effects.end() ? &found->second : nullptr;
	}

	const hb::shared::net::creature_cache_row* content_cache::creature_of(std::uint16_t creature_id) const
	{
		const auto found = m_creatures.find(creature_id);
		return found != m_creatures.end() ? &found->second : nullptr;
	}

	const hb::shared::net::spell_cache_row* content_cache::spell_of(std::uint16_t spell_id) const
	{
		const auto found = m_spells.find(spell_id);
		return found != m_spells.end() ? &found->second : nullptr;
	}

	const hb::shared::net::status_effect_cache_row* content_cache::status_effect_of(
		std::uint16_t status_effect_id) const
	{
		const auto found = m_status_effects.find(status_effect_id);
		return found != m_status_effects.end() ? &found->second : nullptr;
	}

	const std::string* content_cache::script_string_of(std::uint16_t string_id) const
	{
		const auto found = m_script_strings.find(string_id);
		return found != m_script_strings.end() ? &found->second : nullptr;
	}

	bool content_cache::has_status_named(std::string_view internal_name) const
	{
		// a linear scan on purpose: a handful of rows, once per rebuild, not worth a second index
		return std::any_of(m_status_effects.begin(), m_status_effects.end(),
		                   [internal_name](const auto& entry)
		                   { return entry.second.internal_name == internal_name; });
	}

#ifdef DEF_CLAUDE_TESTING
	const hb::shared::net::status_effect_cache_row* content_cache::status_effect_named(
		std::string_view internal_name) const
	{
		const auto found = std::find_if(m_status_effects.begin(), m_status_effects.end(),
		                                [internal_name](const auto& entry)
		                                { return entry.second.internal_name == internal_name; });
		return found != m_status_effects.end() ? &found->second : nullptr;
	}
#endif

	const std::vector<hb::shared::net::npc_offering_row>& content_cache::offerings_of(
		std::uint16_t creature_id) const
	{
		static const std::vector<hb::shared::net::npc_offering_row> none;
		const auto found = m_npc_offerings.find(creature_id);
		return found != m_npc_offerings.end() ? found->second : none;
	}

	const hb::shared::net::npc_greeting_row* content_cache::greeting_of(std::uint32_t greeting_id) const
	{
		const auto found = m_npc_greeting_by_id.find(greeting_id);
		return found != m_npc_greeting_by_id.end() ? &found->second : nullptr;
	}

	const hb::shared::net::npc_talk_node_row* content_cache::talk_node(std::uint32_t node_id) const
	{
		const auto found = m_talk_nodes.find(node_id);
		return found != m_talk_nodes.end() ? &found->second : nullptr;
	}

	const std::vector<hb::shared::net::npc_talk_choice_row>& content_cache::choices_of(
		std::uint32_t node_id) const
	{
		static const std::vector<hb::shared::net::npc_talk_choice_row> none;
		const auto found = m_talk_choices.find(node_id);
		return found != m_talk_choices.end() ? found->second : none;
	}

	const hb::shared::net::gameobject_interaction_cache_row* content_cache::gameobject_interaction_of(
		std::uint32_t gameobject_id) const
	{
		const auto found = m_gameobject_interactions.find(gameobject_id);
		return found != m_gameobject_interactions.end() ? &found->second : nullptr;
	}

	bool content_cache::object_no_see_through(std::uint32_t gameobject_id) const
	{
		return m_no_see_through_objects.contains(gameobject_id);
	}

	std::span<const hb::shared::net::map_tile_flag_cache_row> content_cache::map_tile_flags_of(
		std::uint32_t map_id) const
	{
		const auto found = m_map_tile_flags.find(map_id);
		if (found == m_map_tile_flags.end())
		{
			return {};
		}
		return found->second;
	}

	std::span<const hb::shared::game::footprint_offset> content_cache::object_footprint_of(
		std::uint32_t gameobject_id) const
	{
		const auto found = m_object_footprints.find(gameobject_id);
		if (found == m_object_footprints.end())
		{
			return {};
		}
		return found->second;
	}

#ifdef DEF_CLAUDE_TESTING
	namespace
	{
		constexpr std::string_view self_test_locale = "xxXX"; // not a real locale: proves the served one is echoed
		constexpr std::string_view stray_guid_file = "00000000-0000-0000-0000-000000000000.bin";
		constexpr std::string_view stray_hash_file = "deadbeefdeadbeef.bin";
		constexpr std::string_view foreign_file = "keep.txt";
		constexpr std::string_view foreign_bin_file = "notes.bin"; // a .bin that is not a cache name
		constexpr std::uint64_t bogus_server_hash = 0x1234567812345678ULL;

		std::vector<std::uint8_t> self_test_bytes(std::string_view text)
		{
			return net::serialize_localization_blob({net::localization_row{"k", std::string(text)}});
		}

		std::filesystem::path self_test_file(const std::filesystem::path& dir, std::uint64_t hash)
		{
			return dir / (std::format("{:016x}", hash) + std::string(content_cache::cache_file_extension));
		}

		bool self_test_exists(const std::filesystem::path& path)
		{
			std::error_code ec;
			return std::filesystem::exists(path, ec);
		}

		void self_test_write(const std::filesystem::path& path, std::span<const std::uint8_t> bytes)
		{
			std::error_code ec;
			std::filesystem::create_directories(path.parent_path(), ec);
			std::ofstream stream(path, std::ios::binary | std::ios::trunc);
			stream.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
		}

		net::cache_ledger self_test_ledger(std::initializer_list<std::pair<net::cache_resource, std::uint64_t>> listed)
		{
			net::cache_ledger ledger;
			ledger.locale = std::string(self_test_locale);
			for (const auto& [resource, hash] : listed)
			{
				ledger.resources.push_back({static_cast<std::uint16_t>(resource), hash});
			}
			return ledger;
		}

		bool self_test_wants(const std::optional<net::cache_sync_request>& request, net::cache_resource resource)
		{
			return request.has_value() && std::ranges::any_of(request->resources, [resource](const auto& entry)
			                                                  { return entry.resource == static_cast<std::uint16_t>(resource); });
		}

		net::cache_sync_response self_test_response(net::cache_resource resource, std::vector<std::uint8_t> bytes,
		                                            std::uint64_t claimed_hash)
		{
			net::cache_sync_response response;
			net::cache_sync_response::entry entry;
			entry.resource = static_cast<std::uint16_t>(resource);
			entry.changed = true;
			entry.server_hash = claimed_hash;
			entry.bytes = std::move(bytes);
			response.resources.push_back(std::move(entry));
			return response;
		}

		net::cache_update self_test_update(net::cache_resource resource, std::vector<std::uint8_t> bytes)
		{
			net::cache_update update;
			update.resource = static_cast<std::uint16_t>(resource);
			update.server_hash = hb::shared::util::fnv1a_64(bytes);
			update.bytes = std::move(bytes);
			return update;
		}
	} // namespace

	std::unique_ptr<content_cache> content_cache::in_memory_for_test()
	{
		// the flag is read once, at construction, so restoring it at once leaves every other cache as it was
		const bool was_memory_only = s_memory_only;
		s_memory_only = true;
		std::unique_ptr<content_cache> cache = std::make_unique<content_cache>(std::filesystem::path{});
		s_memory_only = was_memory_only;
		return cache;
	}

	bool content_cache::self_test(const std::filesystem::path& scratch_base)
	{
		using phase = content_cache::ledger_phase;
		static bool s_ran = false; // once per process, however many screens are built
		if (s_ran || s_memory_only)
		{
			return true;
		}
		s_ran = true;
		hb::shared::util::self_test_checks check;
		std::error_code ec;
		// a random per-process folder: bot clients sharing one bin/client never meet in the same files
		const std::filesystem::path scratch = scratch_base / std::format("ledger_self_test_{:08x}", std::random_device{}());
		std::filesystem::remove_all(scratch, ec);
		const std::vector<std::uint8_t> kept = self_test_bytes("kept");
		const std::vector<std::uint8_t> other = self_test_bytes("other");
		const std::vector<std::uint8_t> third = self_test_bytes("third");
		const std::uint64_t kept_hash = hb::shared::util::fnv1a_64(kept);
		const std::uint64_t other_hash = hb::shared::util::fnv1a_64(other);
		const std::uint64_t third_hash = hb::shared::util::fnv1a_64(third);
		constexpr net::cache_resource res_a = net::cache_resource::loc_item;
		constexpr net::cache_resource res_b = net::cache_resource::loc_other;
		constexpr net::cache_resource res_c = net::cache_resource::loc_map;

		{
			// matching file kept, mismatched deleted and wanted, missing wanted
			const std::filesystem::path dir = scratch / "disk";
			self_test_write(self_test_file(dir, kept_hash), kept);
			self_test_write(self_test_file(dir, other_hash), third); // content does not hash to its name
			content_cache cache(dir);
			const auto request = cache.reconcile(
				self_test_ledger({{res_a, kept_hash}, {res_b, other_hash}, {res_c, third_hash}}), phase::login);
			check(!self_test_wants(request, res_a) && cache.localization().resolve("k", {}) == "kept",
			      "ledger: a file that hashes to its name is adopted, not wanted");
			check(self_test_wants(request, res_b) && !self_test_exists(self_test_file(dir, other_hash)),
			      "ledger: a mismatched file is deleted and wanted");
			check(self_test_wants(request, res_c), "ledger: a missing file is wanted");
			check(request.has_value() && request->locale == self_test_locale &&
			          std::ranges::all_of(request->resources, [](const auto& entry) { return entry.client_hash == 0; }),
			      "ledger: one sync request in the served locale, client_hash 0");
			content_cache second(dir);
			check(!second.reconcile(self_test_ledger({{res_a, kept_hash}}), phase::login).has_value(),
			      "ledger: a returning client with every file matching asks for nothing");
		}
		{
			// memory-only mode: no disk reads, writes or deletes
			const bool before = s_memory_only;
			s_memory_only = true;
			const std::filesystem::path dir = scratch / "memory";
			content_cache cache(dir);
			s_memory_only = before;
			cache.apply(self_test_response(res_a, kept, kept_hash));
			check(!cache.reconcile(self_test_ledger({{res_a, kept_hash}}), phase::world).has_value(),
			      "ledger: a resource held in memory is skipped");
			check(self_test_wants(cache.reconcile(self_test_ledger({{res_b, other_hash}}), phase::world), res_b),
			      "ledger: memory-only never adopts from disk");
			check(!self_test_exists(dir), "ledger: memory-only touches no disk");
		}
		{
			// the file is named by the computed hash even when the server claims another
			const std::filesystem::path dir = scratch / "claim";
			content_cache cache(dir);
			cache.apply(self_test_response(res_a, kept, bogus_server_hash));
			check(self_test_exists(self_test_file(dir, kept_hash)) &&
			          !self_test_exists(self_test_file(dir, bogus_server_hash)),
			      "ledger: the file is named by the hash the client computed");
			check(!cache.reconcile(self_test_ledger({{res_a, bogus_server_hash}}), phase::login).has_value(),
			      "ledger: a hash the server got wrong is not re-fetched");
		}
		{
			// identical bytes share one file; a replace deletes it only when no resource still holds it
			const std::filesystem::path dir = scratch / "shared";
			content_cache cache(dir);
			cache.apply(self_test_response(res_a, kept, kept_hash));
			cache.apply(self_test_response(res_b, kept, kept_hash));
			cache.apply(self_test_update(res_a, other));
			check(self_test_exists(self_test_file(dir, kept_hash)) &&
			          self_test_exists(self_test_file(dir, other_hash)),
			      "ledger: a shared-hash file survives one replace");
			cache.apply(self_test_update(res_b, other));
			check(!self_test_exists(self_test_file(dir, kept_hash)),
			      "ledger: the file goes when its last holder is replaced");
		}
		{
			// the login phase's copy of a resource the world serves differently survives the replace
			const std::filesystem::path dir = scratch / "phases";
			self_test_write(self_test_file(dir, kept_hash), kept);
			content_cache cache(dir);
			static_cast<void>(cache.reconcile(self_test_ledger({{res_a, kept_hash}}), phase::login));
			const auto wanted = cache.reconcile(self_test_ledger({{res_a, other_hash}}), phase::world);
			cache.apply(self_test_response(res_a, other, other_hash));
			check(self_test_wants(wanted, res_a) && self_test_exists(self_test_file(dir, kept_hash)) &&
			          self_test_exists(self_test_file(dir, other_hash)),
			      "ledger: a file a ledger named survives the other phase replacing it");
		}
		{
			// the sweep keeps both phases' files and deletes the rest; a direct-to-world session never sweeps
			const std::filesystem::path dir = scratch / "sweep";
			self_test_write(self_test_file(dir, kept_hash), kept);
			self_test_write(self_test_file(dir, other_hash), other);
			self_test_write(dir / stray_guid_file, third);
			self_test_write(dir / stray_hash_file, third);
			self_test_write(dir / foreign_file, third);
			self_test_write(dir / foreign_bin_file, third);
			content_cache cache(dir);
			static_cast<void>(cache.reconcile(self_test_ledger({{res_a, kept_hash}}), phase::login));
			static_cast<void>(cache.reconcile(self_test_ledger({{res_b, other_hash}}), phase::world));
			check(self_test_exists(self_test_file(dir, kept_hash)) &&
			          self_test_exists(self_test_file(dir, other_hash)),
			      "sweep: files named by either phase's ledger are kept");
			check(!self_test_exists(dir / stray_guid_file) && !self_test_exists(dir / stray_hash_file),
			      "sweep: guid-named and unreferenced files are deleted");
			check(self_test_exists(dir / foreign_file) && self_test_exists(dir / foreign_bin_file),
			      "sweep: only cache-named files are touched");
			const std::filesystem::path direct = scratch / "direct";
			self_test_write(direct / stray_guid_file, third);
			content_cache world_only(direct);
			static_cast<void>(world_only.reconcile(self_test_ledger({{res_a, kept_hash}}), phase::world));
			check(self_test_exists(direct / stray_guid_file), "sweep: a direct-to-world session skips it");
		}
		{
			// HB-0557: chunked resources reassemble in order and apply only when whole and hash-true
			const auto chunk = [&](std::uint32_t offset, std::span<const std::uint8_t> part, std::uint32_t total,
			                       std::uint64_t claimed)
			{
				net::cache_sync_response response =
					self_test_response(res_a, std::vector<std::uint8_t>(part.begin(), part.end()), claimed);
				response.resources[0].chunk_offset = offset;
				response.resources[0].total_size = total;
				return response;
			};
			const auto total = static_cast<std::uint32_t>(kept.size());
			const std::size_t half = kept.size() / 2;
			const auto half_offset = static_cast<std::uint32_t>(half);
			const std::span<const std::uint8_t> first_half(kept.data(), half);
			const std::span<const std::uint8_t> second_half(kept.data() + half, kept.size() - half);
			content_cache in_order(scratch / "chunks");
			const bool early = in_order.apply(chunk(0, first_half, total, kept_hash));
			const bool done = in_order.apply(chunk(half_offset, second_half, total, kept_hash));
			check(!early && done && in_order.localization().resolve("k", {}) == "kept",
			      "chunks: in-order chunks apply once complete, not before");
			content_cache gap(scratch / "chunks_gap");
			static_cast<void>(gap.apply(chunk(0, first_half, total, kept_hash)));
			check(!gap.apply(chunk(half_offset + 1, second_half, total, kept_hash)) &&
			          !gap.apply(chunk(half_offset, second_half, total, kept_hash)),
			      "chunks: an out-of-order chunk drops the partial copy");
			content_cache changed(scratch / "chunks_total");
			static_cast<void>(changed.apply(chunk(0, first_half, total, kept_hash)));
			check(!changed.apply(chunk(half_offset, second_half, total + 1, kept_hash)),
			      "chunks: a total that changes mid-stream is refused");
			content_cache over(scratch / "chunks_over");
			static_cast<void>(over.apply(chunk(0, first_half, total, kept_hash)));
			check(!over.apply(chunk(half_offset, kept, total, kept_hash)),
			      "chunks: a chunk running past the total is refused");
			content_cache bad(scratch / "chunks_bad");
			static_cast<void>(bad.apply(chunk(0, first_half, total, other_hash)));
			static_cast<void>(bad.apply(chunk(half_offset, second_half, total, other_hash)));
			check(!bad.localization().has("k"), "chunks: a reassembled resource that fails its hash is discarded");
		}
		std::filesystem::remove_all(scratch, ec);
		return check.ok();
	}
#endif

} // namespace hb::client
