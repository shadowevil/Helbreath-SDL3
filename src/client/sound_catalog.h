#pragma once

#include "sound_settings.h" // sound_channel (the channel every sound declares)

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{
class asset_archives;
}

namespace hb::client::sound_catalog
{

// One declared sound: the data-driven definition behind a symbolic id (stage/client/data/sounds.json
// and music.json). Numeric indices are assigned at load in file order, mirroring item_catalog /
// entity_registry; gameplay code only ever speaks the symbolic id.
struct sound_def
{
	std::string id;                       // symbolic id ("main_menu_ambiance", "ui_click")
	sound_channel channel = sound_channel::effect;
	std::string path;                     // relative to stage/client/sounds/ (music: stage/client/music/)
	std::vector<std::string> variations;  // optional extra paths round-robined with `path`
	int cooldown_ms = 0;                  // minimum ms between retriggers of this sound (anti-spam)
	float gain = 1.0f;                    // per-sound base gain, multiplied under the channel/master mix
	bool loop = false;                    // looping bed (ambiance loops, music tracks)
	bool positional = false;              // pans/attenuates by world distance (defaulted from the channel)
	float pitch_jitter = 0.0f;            // random pitch spread per trigger, +/- this fraction (0 = off)
};

// Loads sounds.json (all channels) and music.json (a lean track list, channel implied music,
// looping implied on) into one catalog. Both files are optional-tolerant at the call site
// (non-fatal): a missing/broken manifest logs and returns false, and the client simply has no
// declared sounds. Reloading replaces the whole catalog.
[[nodiscard]] bool load(const std::filesystem::path& sounds_file, const std::filesystem::path& music_file);

// The VFS equivalent: loads both manifests from in-memory JSON blobs read from the archive set
// (sounds.hba: data/sounds.json, data/music.json). Empty bytes are treated as a missing manifest
// (non-fatal, returns false). Same semantics as the path overload otherwise.
[[nodiscard]] bool load(std::span<const std::uint8_t> sounds_bytes, std::span<const std::uint8_t> music_bytes);

// Warns (never fails the boot) for every declared path whose file is missing under its base
// directory, mirroring item_catalog::verify. Returns false when anything was missing.
bool verify(const std::filesystem::path& sounds_dir, const std::filesystem::path& music_dir);

// The VFS equivalent: warns for every declared sound/music path with no matching archive entry
// ("sounds/<path>" / "music/<path>"). Returns false when anything was missing.
bool verify(const asset_archives& archives);

// The definition behind a symbolic id, or nullptr when the id is not declared (callers no-op).
[[nodiscard]] const sound_def* get(std::string_view id);

// Every loaded definition in id-assignment (file) order - preloading and self-tests iterate this.
[[nodiscard]] const std::vector<sound_def>& all();

[[nodiscard]] std::size_t size();

} // namespace hb::client::sound_catalog
