#pragma once

#include "sound_settings.h" // sound_channel (the channel every sound declares)

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace hb::client
{
	class asset_archives;
}

namespace hb::client::sound_catalog
{

	// Copies of one id one EMITTER may have playing when a sound authors no `max_voices`: the 1999 cap,
	// which stops a volley stacking one launch sound into a blare (enforced in sound_manager).
	constexpr int default_max_voices_per_sound = 2;

	// The manifest spelling of each channel.
	constexpr auto channel_names = std::to_array<std::pair<std::string_view, sound_channel>>({
		{"ambiance", sound_channel::ambiance},
		{"effect", sound_channel::effect},
		{"music", sound_channel::music},
		{"ui", sound_channel::ui},
	});

	// The archive folders a sound's manifest-relative path lives under.
	constexpr std::string_view music_archive_dir = "music/";
	constexpr std::string_view sounds_archive_dir = "sounds/";

	// One declared sound behind a symbolic id (sounds.json / music.json). Indices follow file order;
	// gameplay code only ever speaks the symbolic id.
	struct sound_def
	{
		std::string id;                       // symbolic id ("main_menu_ambiance", "ui_click")
		sound_channel channel = sound_channel::effect;
		std::string path;                     // relative to stage/client/sounds/ (music: stage/client/music/)
		std::vector<std::string> variations;  // optional extra paths round-robined with `path`
		int cooldown_ms = 0;                  // minimum ms between retriggers of this sound (anti-spam)
		int max_voices = default_max_voices_per_sound; // raised by a sound that overlaps itself (footfalls)
		float gain = 1.0f;                    // per-sound base gain, multiplied under the channel/master mix
		bool loop = false;                    // looping bed (ambiance loops, music tracks)
		bool positional = false;              // pans/attenuates by world distance (defaulted from the channel)
		float pitch_jitter = 0.0f;            // random pitch spread per trigger, +/- this fraction (0 = off)
		// > 0: heard out to this many tiles on its own curve, whatever the view (an arrow's far impact, its flight);
		// 0 = the listener's audible radius, like every other positional sound
		float reach_tiles = 0.0f;
		// dB down at reach_tiles: small keeps a far sound clear, large makes a near one fall off fast (0 = the
		// sound_manager default for a reach)
		float reach_edge_db = 0.0f;
		std::vector<std::string> tags;        // optional group names ("rain_outdoor_group"); see ids_with_tag
	};

	// The process-wide catalog the loader fills.
	struct catalog_store
	{
		std::vector<sound_def> sounds;
		std::unordered_map<std::string, std::size_t> by_name;
		// tag -> the ids carrying it, in file order; built once after both manifests load. The views point into
		// `sounds`, so they live until the next load.
		std::unordered_map<std::string, std::vector<std::string_view>> by_tag;
	};

	// Loads both manifests from the archive set (sounds.hba: data/sounds.json, data/music.json) into one
	// catalog. Non-fatal: empty bytes or a broken manifest logs and returns false. Reloading replaces it all.
	[[nodiscard]] bool load(std::span<const std::uint8_t> sounds_bytes, std::span<const std::uint8_t> music_bytes);

	// Warns for every declared sound/music path with no matching archive entry
	// ("sounds/<path>" / "music/<path>"). Returns false when anything was missing.
	bool verify(const asset_archives& archives);

	// The archive entry a manifest-relative path lives at, by the sound's channel.
	[[nodiscard]] std::string archive_entry(sound_channel channel, std::string_view relative_path);

	// The definition behind a symbolic id, or nullptr when the id is not declared (callers no-op).
	[[nodiscard]] const sound_def* get(std::string_view id);

	// The ids tagged `tag` in file order (empty when none carries it). The span stays valid until the next load().
	[[nodiscard]] std::span<const std::string_view> ids_with_tag(std::string_view tag);

} // namespace hb::client::sound_catalog
