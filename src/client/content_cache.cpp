#include "content_cache.h"

#include "shared/util/hash.h"
#include "shared/util/log.h"

#include <algorithm>
#include <format>
#include <fstream>
#include <iterator>
#include <optional>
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
		: m_directory(std::move(directory))
	{
		std::error_code ec;
		std::filesystem::create_directories(m_directory, ec);
		if (ec)
		{
			hb::log::warning("cache: could not create cache directory '{}' ({}) - cache disabled this session",
			                 m_directory.string(), ec.message());
		}
	}

	std::filesystem::path content_cache::path_of(net::cache_resource resource) const
	{
		return m_directory / (file_id(resource) + std::string(cache_file_extension));
	}

	bool content_cache::is_localized(net::cache_resource resource)
	{
		return static_cast<std::uint16_t>(resource) >= localized_resource_id_threshold;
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
		default:
			return "unknown";
		}
	}

	std::string content_cache::file_id(net::cache_resource resource)
	{
		const std::string seed = std::string(file_id_seed) + std::to_string(static_cast<std::uint16_t>(resource));
		const std::uint64_t a = hb::shared::util::fnv1a_64(seed);
		const std::uint64_t b = hb::shared::util::fnv1a_64(seed + std::string(file_id_salt));
		return std::format("{:08x}-{:04x}-{:04x}-{:04x}-{:012x}", static_cast<std::uint32_t>(a >> guid_first_shift),
		                   static_cast<std::uint16_t>(a >> guid_second_shift), static_cast<std::uint16_t>(a),
		                   static_cast<std::uint16_t>(b >> guid_fourth_shift), b & guid_last_mask);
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

	void content_cache::store(net::cache_resource resource, std::vector<std::uint8_t> bytes)
	{
		const std::uint64_t hash = hb::shared::util::fnv1a_64(bytes);
		if (!write_file(path_of(resource), bytes))
		{
			hb::log::warning("cache: failed to write '{}' - it will re-fetch next session", resource_label(resource));
		}
		m_blobs[resource] = blob{std::move(bytes), hash};
	}

	void content_cache::load(std::span<const net::cache_resource> resources)
	{
		for (const net::cache_resource resource : resources)
		{
			std::optional<std::vector<std::uint8_t>> bytes = read_file(path_of(resource));
			if (!bytes.has_value())
			{
				continue; // nothing cached yet for this resource; the handshake will fetch it
			}
			const std::uint64_t hash = hb::shared::util::fnv1a_64(*bytes);
			m_blobs[resource] = blob{std::move(*bytes), hash};
		}
		rebuild_derived();
		hb::log::info("cache: loaded {} resource(s) from '{}' ({} string(s), {} preset(s), {} item(s), {} "
		              "creature(s), {} spell(s), {} status(es))",
		              m_blobs.size(), m_directory.string(), m_localization.size(), m_presets.size(),
		              m_items.size(), m_creatures.size(), m_spells.size(), m_status_effects.size());
	}

	net::cache_sync_request content_cache::build_request(std::string locale,
	                                                     std::span<const net::cache_resource> resources) const
	{
		net::cache_sync_request request;
		request.locale = std::move(locale);
		request.resources.reserve(resources.size());
		for (const net::cache_resource resource : resources)
		{
			net::cache_sync_request::entry entry;
			entry.resource = static_cast<std::uint16_t>(resource);
			const auto found = m_blobs.find(resource);
			entry.client_hash = found != m_blobs.end() ? found->second.hash : 0;
			request.resources.push_back(entry);
		}
		return request;
	}

	bool content_cache::apply(const net::cache_sync_response& response)
	{
		bool changed = false;
		for (const net::cache_sync_response::entry& entry : response.resources)
		{
			if (!entry.changed)
			{
				continue; // the client's copy is already current
			}
			const net::cache_resource resource = static_cast<net::cache_resource>(entry.resource);
			store(resource, entry.bytes);
			changed = true;
			hb::log::info("cache: refreshed '{}' ({} byte(s), hash {:016x})", resource_label(resource),
			              entry.bytes.size(), entry.server_hash);
		}
		if (changed)
		{
			rebuild_derived();
		}
		return changed;
	}

	bool content_cache::apply(const net::cache_update& update)
	{
		const net::cache_resource resource = static_cast<net::cache_resource>(update.resource);
		store(resource, update.bytes);
		rebuild_derived();
		hb::log::info("cache: applied pushed update for '{}' ({} byte(s), hash {:016x})", resource_label(resource),
		              update.bytes.size(), update.server_hash);
		return true;
	}

	void content_cache::rebuild_derived()
	{
		++m_generation; // let per-frame consumers detect a real change (see generation())

		// merge every loc_* resource's rows into one localization table
		std::vector<net::localization_row> rows;
		for (const auto& [resource, held] : m_blobs)
		{
			if (!is_localized(resource))
			{
				continue;
			}
			std::vector<net::localization_row> parsed = net::parse_localization_blob(held.bytes);
			rows.insert(rows.end(), std::make_move_iterator(parsed.begin()),
			            std::make_move_iterator(parsed.end()));
		}
		m_localization.reset(std::move(rows));

		// the archetype presets (structure resource)
		m_presets.clear();
		const auto presets = m_blobs.find(net::cache_resource::archetype_presets);
		if (presets != m_blobs.end())
		{
			m_presets = net::parse_archetype_blob(presets->second.bytes);
		}

		// the item definitions, keyed by item id (the client resolves an owned/ground item from its item_id), and the
		// item effects their slots name, by effect id - one blob, so a slot never names an effect it lacks
		m_items.clear();
		m_item_effects.clear();
		const auto items = m_blobs.find(net::cache_resource::items);
		if (items != m_blobs.end())
		{
			net::item_catalog_cache catalog = net::parse_items_blob(items->second.bytes);
			for (const net::item_effect_cache_row& effect : catalog.effects)
			{
				m_item_effects.emplace(effect.id, effect);
			}
			for (net::item_cache_row& row : catalog.items)
			{
				const std::uint16_t id = row.id;
				m_items.emplace(id, std::move(row));
			}
		}

		// the creature templates, keyed by template id (the client resolves a streamed creature from its id)
		m_creatures.clear();
		const auto creatures = m_blobs.find(net::cache_resource::creatures);
		if (creatures != m_blobs.end())
		{
			for (net::creature_cache_row& row : net::parse_creatures_blob(creatures->second.bytes))
			{
				const std::uint16_t id = row.id;
				m_creatures.emplace(id, std::move(row));
			}
		}

		// the spell definitions, keyed by hb_world spell id (the wire carries the id and nothing else)
		m_spells.clear();
		const auto spells = m_blobs.find(net::cache_resource::spells);
		if (spells != m_blobs.end())
		{
			for (net::spell_cache_row& row : net::parse_spells_blob(spells->second.bytes))
			{
				const std::uint16_t id = row.id;
				m_spells.emplace(id, std::move(row));
			}
		}

		// the status catalog, keyed by hb_world status_effects id: the only way to name, tint or aura a status (4.39)
		m_status_effects.clear();
		const auto statuses = m_blobs.find(net::cache_resource::status_effects);
		if (statuses != m_blobs.end())
		{
			for (net::status_effect_cache_row& row : net::parse_status_effects_blob(statuses->second.bytes))
			{
				const std::uint16_t id = row.id;
				m_status_effects.emplace(id, std::move(row));
			}
		}

		// the click-to-use object types, keyed by gameobject catalog id (object_appeared.gameobject_id)
		m_gameobject_interactions.clear();
		const auto interactions = m_blobs.find(net::cache_resource::gameobject_interactions);
		if (interactions != m_blobs.end())
		{
			for (const net::gameobject_interaction_cache_row& row :
			     net::parse_gameobject_interactions_blob(interactions->second.bytes))
			{
				m_gameobject_interactions.emplace(row.gameobject_id, row);
			}
		}

		// the object footprints, keyed by gameobject catalog id: the tiles a placement of that type blocks
		m_object_footprints.clear();
		const auto footprints = m_blobs.find(net::cache_resource::object_footprints);
		if (footprints != m_blobs.end())
		{
			for (net::object_footprint_cache_row& row : net::parse_object_footprints_blob(footprints->second.bytes))
			{
				const std::uint32_t id = row.gameobject_id;
				m_object_footprints.insert_or_assign(id, std::move(row.tiles));
			}
		}

		// the NPC dialogue views; offerings and choices re-sort from id order to their authored sort_order
		m_npc_offerings.clear();
		m_npc_greeting_by_id.clear();
		m_talk_nodes.clear();
		m_talk_choices.clear();
		const auto dialogue = m_blobs.find(net::cache_resource::npc_dialogue);
		if (dialogue != m_blobs.end())
		{
			net::npc_dialogue_cache parsed = net::parse_npc_dialogue_blob(dialogue->second.bytes);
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
			// confirms the dialogue structure was parsed, not just stored, on every rebuild
			hb::log::info("cache: npc dialogue parsed ({} offering(s), {} greeting(s), {} node(s), {} choice(s))",
			              parsed.offerings.size(), parsed.greetings.size(), parsed.nodes.size(),
			              parsed.choices.size());
		}
	}

	const hb::shared::net::item_cache_row* content_cache::item_of(std::uint16_t item_id) const
	{
		const auto found = m_items.find(item_id);
		return found != m_items.end() ? &found->second : nullptr;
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

	bool content_cache::has_status_named(std::string_view internal_name) const
	{
		// a linear scan on purpose: a handful of rows, once per rebuild, not worth a second index
		return std::any_of(m_status_effects.begin(), m_status_effects.end(),
		                   [internal_name](const auto& entry)
		                   { return entry.second.internal_name == internal_name; });
	}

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

} // namespace hb::client
