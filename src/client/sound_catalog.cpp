#include "sound_catalog.h"

#include "asset_archives.h"
#include "client_config.h"

#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <string>
#include <utility>

namespace hb::client::sound_catalog
{
	// A free-function API (sound_catalog.h), so the store accessor and parse helpers have no class to belong to.
	namespace
	{

		catalog_store& store()
		{
			static catalog_store data;
			return data;
		}

		bool parse_channel(const std::string& text, sound_channel& out)
		{
			for (const auto& [name, channel] : channel_names)
			{
				if (text == name)
				{
					out = channel;
					return true;
				}
			}
			return false;
		}

		// world channels (effect / ambiance) default positional; interface channels (ui / music) are flat.
		// A per-sound "positional" key overrides either way (a flat ambiance bed like the menu loop).
		[[nodiscard]] bool default_positional(sound_channel channel)
		{
			return channel == sound_channel::effect || channel == sound_channel::ambiance;
		}

		// one entry from either manifest. music.json entries pass lean=true: channel/loop are implied
		// (music, looping) rather than required keys, though explicit keys still win if authored.
		bool parse_entry(const nlohmann::json& node, bool lean_music, sound_def& out)
		{
			out.id = node.at("id").get<std::string>();
			if (lean_music)
			{
				out.channel = sound_channel::music;
				out.loop = true;
			}
			if (node.contains("channel") && !node.at("channel").is_null())
			{
				const std::string channel_text = node.at("channel").get<std::string>();
				if (!parse_channel(channel_text, out.channel))
				{
					log::warning("sound catalog: '{}' has unknown channel '{}' - entry skipped", out.id, channel_text);
					return false;
				}
			}
			else if (!lean_music)
			{
				log::warning("sound catalog: '{}' is missing its required channel - entry skipped", out.id);
				return false;
			}
			out.path = node.at("path").get<std::string>();
			if (node.contains("variations") && !node.at("variations").is_null())
			{
				for (const auto& variation : node.at("variations"))
				{
					out.variations.push_back(variation.get<std::string>());
				}
			}
			if (node.contains("cooldown_ms") && !node.at("cooldown_ms").is_null())
			{
				out.cooldown_ms = node.at("cooldown_ms").get<int>();
			}
			if (node.contains("max_voices") && !node.at("max_voices").is_null())
			{
				const int authored = node.at("max_voices").get<int>();
				if (authored < 1)
				{
					// 0 or negative would silence the sound rather than mean "unlimited": keep the default
					log::warning("sound catalog: '{}' has max_voices {} (must be >= 1) - keeping {}", out.id,
					             authored, out.max_voices);
				}
				else
				{
					out.max_voices = authored;
				}
			}
			if (node.contains("gain") && !node.at("gain").is_null())
			{
				out.gain = node.at("gain").get<float>();
			}
			if (node.contains("loop") && !node.at("loop").is_null())
			{
				out.loop = node.at("loop").get<bool>();
			}
			out.positional = default_positional(out.channel);
			if (node.contains("positional") && !node.at("positional").is_null())
			{
				out.positional = node.at("positional").get<bool>();
			}
			if (node.contains("pitch_jitter") && !node.at("pitch_jitter").is_null())
			{
				out.pitch_jitter = node.at("pitch_jitter").get<float>();
			}
			if (node.contains("reach_tiles") && !node.at("reach_tiles").is_null())
			{
				const float authored = node.at("reach_tiles").get<float>();
				if (authored < 0.0f)
				{
					log::warning("sound catalog: '{}' has reach_tiles {} (must be >= 0) - using the view's reach",
					             out.id, authored);
				}
				else
				{
					out.reach_tiles = authored;
				}
			}
			if (node.contains("reach_edge_db") && !node.at("reach_edge_db").is_null())
			{
				const float authored = node.at("reach_edge_db").get<float>();
				if (authored < 0.0f)
				{
					log::warning("sound catalog: '{}' has reach_edge_db {} (must be >= 0) - using the default",
					             out.id, authored);
				}
				else
				{
					out.reach_edge_db = authored;
				}
			}
			if (node.contains("tags") && !node.at("tags").is_null())
			{
				for (const auto& tag : node.at("tags"))
				{
					out.tags.push_back(tag.get<std::string>());
				}
			}
			return true;
		}

		// appends one parsed manifest's entries into the store; array_key names the top-level list
		// ("sounds" / "tracks"). Skipped/duplicate entries log but the rest still loads.
		void ingest(const nlohmann::json& document, std::string_view array_key, bool lean_music, catalog_store& data)
		{
			for (const auto& entry : document.at(array_key))
			{
				sound_def sound;
				if (!parse_entry(entry, lean_music, sound))
				{
					continue; // skipped entries were logged; the rest of the manifest still loads
				}
				if (data.by_name.contains(sound.id))
				{
					log::warning("sound catalog: duplicate id '{}' - keeping the first", sound.id);
					continue;
				}
				const std::size_t index = data.sounds.size();
				data.by_name.emplace(sound.id, index);
				data.sounds.push_back(std::move(sound));
			}
		}

		// appends one manifest's entries from an in-memory JSON blob (the archive VFS). Empty bytes are a
		// missing manifest; a broken blob logs. `label` names it in log lines.
		bool load_bytes(std::span<const std::uint8_t> bytes, std::string_view array_key, bool lean_music,
		                catalog_store& data, std::string_view label)
		{
			if (bytes.empty())
			{
				log::error("sound manifest missing: {}", label);
				return false;
			}
			try
			{
				ingest(client_config::parse_with_comments(bytes.begin(), bytes.end()), array_key,
				       lean_music, data);
				return true;
			}
			catch (const std::exception& error)
			{
				log::error("sound manifest parse failed ({}): {}", label, error.what());
				return false;
			}
		}

		// the load-summary line, once both manifests are ingested.
		void log_load_summary(const catalog_store& data)
		{
			std::size_t track_count = 0;
			for (const sound_def& sound : data.sounds)
			{
				if (sound.channel == sound_channel::music)
				{
					++track_count;
				}
			}
			log::info("sound catalog loaded: {} sound(s), {} music track(s)", data.sounds.size() - track_count,
			          track_count);
		}

	} // namespace

	bool load(std::span<const std::uint8_t> sounds_bytes, std::span<const std::uint8_t> music_bytes)
	{
		catalog_store& data = store();
		data.sounds.clear();
		data.by_name.clear();
		data.by_tag.clear();
		const bool sounds_ok = load_bytes(sounds_bytes, "sounds", false, data, "sounds.json");
		const bool music_ok = load_bytes(music_bytes, "tracks", true, data, "music.json");
		// the sounds vector has stopped growing, so these views stay put until the next load
		for (const sound_def& sound : data.sounds)
		{
			for (const std::string& tag : sound.tags)
			{
				data.by_tag[tag].push_back(sound.id);
			}
		}
		log_load_summary(data);
		return sounds_ok && music_ok;
	}

	std::string archive_entry(sound_channel channel, std::string_view relative_path)
	{
		std::string entry(channel == sound_channel::music ? music_archive_dir : sounds_archive_dir);
		entry.append(relative_path);
		return entry;
	}

	bool verify(const asset_archives& archives)
	{
		const catalog_store& data = store();
		int missing = 0;
		const auto check = [&](const sound_def& sound, const std::string& relative)
		{
			const std::string entry = archive_entry(sound.channel, relative);
			if (!archives.contains(entry))
			{
				log::warning("sound catalog: entry missing for '{}' (expected {})", sound.id, entry);
				++missing;
			}
		};
		for (const sound_def& sound : data.sounds)
		{
			check(sound, sound.path);
			for (const std::string& variation : sound.variations)
			{
				check(sound, variation);
			}
		}
		if (missing > 0)
		{
			log::warning("sound catalog verify: {} missing entr(ies)", missing);
		}
		return missing == 0;
	}

	const sound_def* get(std::string_view id)
	{
		const catalog_store& data = store();
		const auto found = data.by_name.find(std::string{id});
		return found != data.by_name.end() ? &data.sounds[found->second] : nullptr;
	}

	std::span<const std::string_view> ids_with_tag(std::string_view tag)
	{
		const catalog_store& data = store();
		const auto found = data.by_tag.find(std::string{tag});
		if (found == data.by_tag.end())
		{
			return {};
		}
		return found->second;
	}

} // namespace hb::client::sound_catalog
