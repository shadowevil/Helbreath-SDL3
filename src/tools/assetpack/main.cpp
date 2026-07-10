// assetpack - recipe-driven asset packer for the .hba archive format.
//
//   assetpack <recipe.json>
//
// Reads a recipe describing source assets to pack into an existing .hba (paths are relative to the
// current directory - run from the repo root). Each entry can be converted (e.g. WAV -> OGG via
// ffmpeg) or copied verbatim, then it is put into the target archive; sound entries also register
// themselves in the archive's data/sounds.json manifest. A manifest-only entry (a "sound" block with
// no "source") just tweaks an existing sound's fields (e.g. gain). The recipe carries a human-readable
// `description` per asset ("what the original used it for") as durable provenance.
//
// An "effect_sheets" recipe is a different shape: it rebuilds an effects .hba WHOLESALE from the
// pak_tool extraction tree (decoding each straight-alpha sheet PNG to RGBA and packing it as a
// spritesheet entry), embedding the effects.json manifest as an archive entry - no loose side-car.
//
// This is a BUILD/dev tool, not shipped in the game; it consumes the vendored hb::hba library and the
// stb single-header PNG decoder.

#include "hba/archive.h"

#include "shared/util/log.h"

#include <nlohmann/json.hpp>
#include <stb/stb_image.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

namespace fs = std::filesystem;
using json = nlohmann::json;
using hb::log;

namespace
{

constexpr int default_ogg_quality = 4;   // ffmpeg -q:a for libvorbis (good quality, tiny SFX)
constexpr const char* sounds_manifest = "data/sounds.json";
constexpr const char* sounds_array_key = "sounds";

std::string read_text(const fs::path& path)
{
	std::ifstream in(path, std::ios::binary);
	if (!in)
	{
		throw std::runtime_error("cannot read " + path.string());
	}
	return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

std::vector<std::uint8_t> read_bytes(const fs::path& path)
{
	std::ifstream in(path, std::ios::binary);
	if (!in)
	{
		throw std::runtime_error("cannot read " + path.string());
	}
	return std::vector<std::uint8_t>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

// Encodes any ffmpeg-readable audio (WAV, MP3, ...) to OGG Vorbis, returning the encoded bytes.
// ffmpeg auto-detects the input format, so this covers every "*_to_ogg" convert value. The whole
// command is wrapped in an extra pair of quotes so cmd.exe does not strip the ffmpeg path's quotes.
std::vector<std::uint8_t> convert_to_ogg(const fs::path& ffmpeg, const fs::path& source, int quality,
                                         const fs::path& scratch_dir)
{
	fs::create_directories(scratch_dir);
	const fs::path out = scratch_dir / (source.stem().string() + ".ogg");
	std::error_code ec;
	fs::remove(out, ec);
	const std::string inner = "\"" + ffmpeg.string() + "\" -hide_banner -loglevel error -y -i \""
	                          + source.string() + "\" -c:a libvorbis -q:a " + std::to_string(quality) + " \""
	                          + out.string() + "\"";
	const std::string command = "\"" + inner + "\""; // cmd.exe strips the outer pair
	const int rc = std::system(command.c_str());
	if (rc != 0 || !fs::exists(out))
	{
		throw std::runtime_error("ffmpeg failed (rc " + std::to_string(rc) + ") for " + source.string());
	}
	return read_bytes(out);
}

// Merges one sound entry into the in-memory sounds.json document: for an existing sound (matched by
// id) it overwrites only the provided fields and keeps the rest, so a manifest-only recipe entry can
// change a single field (e.g. gain) without restating the whole definition; a new id is appended.
void register_sound(json& sounds_doc, const json& sound)
{
	const std::string id = sound.at("id").get<std::string>();
	json& list = sounds_doc.at(sounds_array_key);
	for (json& existing : list)
	{
		if (existing.value("id", std::string{}) == id)
		{
			existing.update(sound); // overwrite only the provided keys
			return;
		}
	}
	list.push_back(sound); // a new sound
}

// ---- effect_sheets: rebuild an effects .hba wholesale from the pak_tool extraction tree ----------

// RGBA is the pixel format the client feeds straight to create_texture (asset_archives::decode_sprite
// hands materialize()'s bytes to the GPU as-is), so we decode PNGs to exactly 4 channels.
constexpr int rgba_channels = 4;

// Marks weapon art that slipped into the effect paks; guard against it even though none should remain.
constexpr const char* excluded_marker = "magicwand";

std::string to_lower(std::string text)
{
	std::transform(text.begin(), text.end(), text.begin(),
	               [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
	return text;
}

// Decodes a PNG file to tightly packed RGBA (width*height*4 bytes, row-major). Throws on any failure.
std::vector<std::uint8_t> decode_png_rgba(const fs::path& path, int& out_width, int& out_height)
{
	int channels_in_file = 0;
	unsigned char* pixels =
		stbi_load(path.string().c_str(), &out_width, &out_height, &channels_in_file, rgba_channels);
	if (pixels == nullptr)
	{
		throw std::runtime_error("stbi_load failed for " + path.string() + ": " + stbi_failure_reason());
	}
	const std::size_t byte_count = static_cast<std::size_t>(out_width) * out_height * rgba_channels;
	std::vector<std::uint8_t> rgba(pixels, pixels + byte_count);
	stbi_image_free(pixels);
	return rgba;
}

// One packed effect's metadata, retained so effects.json can be emitted sorted by id after packing.
struct effect_record
{
	std::string id;
	std::string sheet;
	int frame_count = 0;
	int width = 0;
	int height = 0;
	int frame_ms = 0;
	std::string blend;
	int frames_per_direction = 0; // >0 = a directional sheet (8 facings x this many frames); 0 = not directional
	bool casts_shadow = false;    // effect draws a drop shadow
	json light;                   // raw per-effect light object (null = no light)
};

// One authored effect from the recipe: a descriptive id, the source sheet PNG it draws from (by stem,
// e.g. "EFFECT_008"), an optional explicit frame-index subset (for splitting a multi-effect sheet into
// per-effect entries), and optional per-effect blend / frame_ms overrides of the block defaults.
struct effect_def
{
	std::string id;
	std::string src;             // source sheet stem (the extractor's image filename without .png)
	std::vector<int> frames;     // explicit frame indices to carve; empty = use the whole sheet in order
	int frame_ms = 0;            // 0 = inherit the block default
	std::string blend;          // empty = inherit the block default
	int frames_per_direction = 0; // >0 = a directional sheet (8 facings x this many frames), e.g. a missile
	bool center_origin = false;  // true = pivot EACH frame at its own centre (-w/2, -h/2), so the sprite
	                             // centre is the draw origin (overrides pivot below)
	bool keep_pivots = false;    // true = KEEP the extractor's VERTICAL per-frame pivots (they animate a rise)
	                             // but centre horizontally, so the effect sits on the caster; (pivot_x,
	                             // pivot_y) fine-tunes the seat
	bool casts_shadow = false;   // draw a sun-directional drop shadow of the sprite (light effects do not)
	json light;                  // raw per-effect light object, passed THROUGH to effects.json; null = none
	std::int16_t pivot_x = 0;    // per-effect draw pivot applied to EVERY frame, REPLACING the auto-extracted
	std::int16_t pivot_y = 0;    // per-frame pivots (which drift the animation). Default 0 = no offset; these
	                             // are hand-authored per effect later via a recipe "pivot": [x, y] entry.
};

// Turns one manifest frame object into an hba frame record (atlas rect + pivot, all we need on disk).
hb::hba::frame to_frame(const json& f)
{
	hb::hba::frame frame;
	frame.x = static_cast<std::uint16_t>(f.at("x").get<int>());
	frame.y = static_cast<std::uint16_t>(f.at("y").get<int>());
	frame.w = static_cast<std::uint16_t>(f.at("width").get<int>());
	frame.h = static_cast<std::uint16_t>(f.at("height").get<int>());
	frame.pivot_x = static_cast<std::int16_t>(f.at("pivot_x").get<int>());
	frame.pivot_y = static_cast<std::int16_t>(f.at("pivot_y").get<int>());
	return frame;
}

// Reads a sprite's frame array into hba frame records. With no subset, all frames in sheet order; with
// a subset, only the listed indices (in the listed order, renumbered from 0) so a split entry is a
// self-contained sheet spanning ONLY its own effect's frames. The atlas rects still point into the
// shared source PNG - the extra frames are simply unreferenced texture area, never drawn. Every frame
// takes the effect's single authored pivot (pivot_x, pivot_y), NOT the extractor's per-frame pivots:
// those were auto-computed bounding-box centres that drift the animation frame to frame. 0 = no offset.
std::vector<hb::hba::frame> read_frames(const json& sprite, const std::vector<int>& subset,
                                        std::int16_t pivot_x, std::int16_t pivot_y, bool center_origin,
                                        bool keep_pivots)
{
	const json& all = sprite.at("frames");
	std::vector<hb::hba::frame> frames;
	const auto emit = [&](const json& f)
	{
		hb::hba::frame frame = to_frame(f); // frame.pivot_* holds the extractor's original per-frame pivot
		if (keep_pivots)
		{
			// KEEP the extractor's VERTICAL pivot (it animates the rise) but CENTRE horizontally per frame, so
			// the effect sits on the caster instead of at the art's baked horizontal anchor. (pivot_x, pivot_y)
			// is an authored fine-tune offset added on top.
			frame.pivot_x = static_cast<std::int16_t>(-(frame.w / 2) + pivot_x);
			frame.pivot_y = static_cast<std::int16_t>(frame.pivot_y + pivot_y);
		}
		else if (center_origin)
		{
			// centre the origin on each frame (a projectile/impact draws about its middle, not top-left)
			frame.pivot_x = static_cast<std::int16_t>(-(frame.w / 2));
			frame.pivot_y = static_cast<std::int16_t>(-(frame.h / 2));
		}
		else
		{
			frame.pivot_x = pivot_x; // the authored per-effect pivot overrides the drifting extracted one
			frame.pivot_y = pivot_y;
		}
		frames.push_back(frame);
	};
	if (subset.empty())
	{
		for (const json& f : all)
		{
			emit(f);
		}
		return frames;
	}
	const int total = static_cast<int>(all.size());
	for (const int index : subset)
	{
		if (index < 0 || index >= total)
		{
			throw std::runtime_error("frame index " + std::to_string(index) + " out of range (sheet has "
			                         + std::to_string(total) + " frames)");
		}
		emit(all.at(static_cast<std::size_t>(index)));
	}
	return frames;
}

// Locates the single "*_manifest.json" inside an extracted folder (its stem may differ from the pak).
fs::path find_manifest(const fs::path& folder)
{
	for (const fs::directory_entry& file : fs::directory_iterator(folder))
	{
		if (file.is_regular_file() && file.path().filename().string().ends_with("_manifest.json"))
		{
			return file.path();
		}
	}
	return {};
}

// A single source sheet PNG, decoded once and shared by every effect that carves frames out of it.
struct source_sheet
{
	std::vector<std::uint8_t> rgba;
	int width = 0;
	int height = 0;
	json sprite; // a copy of the manifest sprite (owns the frame array), decoupled from the parse buffer
};

// Reads the recipe's "effects" list into effect_defs. Each names ONE logical effect: a descriptive id,
// its source sheet stem, an optional frame-index subset (a split), and optional blend / frame_ms.
std::vector<effect_def> read_effect_defs(const json& block)
{
	if (!block.contains("effects"))
	{
		throw std::runtime_error("effect_sheets recipe has no 'effects' list (id -> source-sheet mapping)");
	}
	std::vector<effect_def> defs;
	for (const json& item : block.at("effects"))
	{
		effect_def def;
		def.id = item.at("id").get<std::string>();
		def.src = item.at("src").get<std::string>();
		if (item.contains("frames"))
		{
			def.frames = item.at("frames").get<std::vector<int>>();
		}
		def.frame_ms = item.value("frame_ms", 0);
		def.blend = item.value("blend", std::string{});
		def.frames_per_direction = std::max(0, item.value("frames_per_direction", 0)); // 0 = not directional
		def.center_origin = item.value("center_origin", false); // pivot each frame at its own centre
		def.keep_pivots = item.value("keep_pivots", false);     // keep the extractor's animating pivots
		def.casts_shadow = item.value("shadow", false);
		if (item.contains("light")) // passed through verbatim to effects.json (the client parses its keys)
		{
			def.light = item.at("light");
		}
		if (item.contains("pivot")) // optional [x, y] draw offset, applied to every frame; default 0 (none)
		{
			const auto pivot = item.at("pivot").get<std::vector<int>>();
			if (pivot.size() >= 2)
			{
				def.pivot_x = static_cast<std::int16_t>(pivot[0]);
				def.pivot_y = static_cast<std::int16_t>(pivot[1]);
			}
		}
		defs.push_back(std::move(def));
	}
	return defs;
}

// Builds an effects .hba WHOLESALE (a fresh archive - effects are rebuilt every run, never appended):
// decodes each source sheet PNG under <root>/*_extracted/ once and packs ONE spritesheet entry per
// authored effect at sprites/effects/<id> (so the hba entry name equals its descriptive id), carving a
// frame subset when the effect is a split of a multi-effect source sheet. It then embeds the
// effects.json manifest as an internal archive entry (mirroring how sounds.json lives inside
// sounds.hba) - no loose side-car file is written. Names, splits, and playback defaults come from the
// recipe's effect_sheets block.
void pack_effect_sheets(const fs::path& target, const json& block)
{
	const fs::path root = block.at("root").get<std::string>();
	const std::string prefix = block.at("prefix").get<std::string>();
	const std::string manifest_path = block.at("manifest").get<std::string>();
	const int default_frame_ms = block.at("frame_ms").get<int>();
	const std::string default_blend = block.at("blend").get<std::string>();

	if (!fs::is_directory(root))
	{
		throw std::runtime_error("effect_sheets root not found: " + root.string() + " (run from the repo root)");
	}

	std::vector<effect_def> defs = read_effect_defs(block);

	// Index the source sheets by their image stem (e.g. "EFFECT_008"), decoding each PNG exactly once so
	// several split effects can share one atlas. Stems are globally unique because each pak prefixes its
	// own name onto its images.
	std::unordered_map<std::string, source_sheet> sheets;
	int folder_count = 0;

	for (const fs::directory_entry& dir : fs::directory_iterator(root))
	{
		if (!dir.is_directory())
		{
			continue;
		}
		const std::string dir_name = dir.path().filename().string();
		if (!dir_name.ends_with("_extracted"))
		{
			continue;
		}
		if (to_lower(dir_name).find(excluded_marker) != std::string::npos)
		{
			log::warning("skipping weapon-art folder {}", dir_name);
			continue;
		}

		const fs::path found = find_manifest(dir.path());
		if (found.empty())
		{
			log::warning("no manifest in {} - skipped", dir_name);
			continue;
		}

		const json manifest = json::parse(read_text(found), nullptr, true, true);
		const std::string pak = manifest.at("pak").get<std::string>();
		if (to_lower(pak).find(excluded_marker) != std::string::npos)
		{
			log::warning("skipping weapon-art pak {}", pak);
			continue;
		}
		++folder_count;

		for (const json& sprite : manifest.at("sprites"))
		{
			if (sprite.value("empty", false) || !sprite.contains("image"))
			{
				continue;
			}
			const std::string image = sprite.at("image").get<std::string>();
			const std::string stem = fs::path(image).stem().string();
			int width = 0;
			int height = 0;
			std::vector<std::uint8_t> rgba = decode_png_rgba(dir.path() / image, width, height);
			sheets[stem] = source_sheet{std::move(rgba), width, height, sprite};
		}
	}

	hb::hba::archive archive; // fresh, empty archive - effects.hba is written clean every run
	std::vector<effect_record> records;
	std::unordered_map<std::string, bool> seen_ids;
	std::unordered_map<std::string, bool> referenced_sheets;
	long total_frames = 0;

	for (const effect_def& def : defs)
	{
		const auto sheet_it = sheets.find(def.src);
		if (sheet_it == sheets.end())
		{
			throw std::runtime_error("effect '" + def.id + "' names unknown source sheet '" + def.src
			                         + "' (no such PNG under " + root.string() + ")");
		}
		if (seen_ids.contains(def.id))
		{
			throw std::runtime_error("duplicate effect id '" + def.id + "'");
		}
		seen_ids.emplace(def.id, true);
		referenced_sheets.emplace(def.src, true);
		const source_sheet& source = sheet_it->second;

		hb::hba::spritesheet_meta meta;
		meta.sheet_w = static_cast<std::uint16_t>(source.width);
		meta.sheet_h = static_cast<std::uint16_t>(source.height);
		// Effects are 1:1 (not HD-baked), so the on-screen footprint equals the sheet size.
		meta.logical_w = meta.sheet_w;
		meta.logical_h = meta.sheet_h;
		meta.frames = read_frames(source.sprite, def.frames, def.pivot_x, def.pivot_y, def.center_origin,
		                          def.keep_pivots);

		const int frame_count = static_cast<int>(meta.frames.size());
		const std::string sheet = prefix + def.id;

		hb::hba::entry packed;
		packed.path = sheet;
		packed.raw = source.rgba; // shared atlas bytes (a split entry references only its own frames)
		packed.meta = std::move(meta);
		packed.compress = true; // zstd on save - RGBA sheets with lots of transparent run well
		archive.put(std::move(packed));

		effect_record record;
		record.id = def.id;
		record.sheet = sheet;
		record.frame_count = frame_count;
		record.width = source.width;
		record.height = source.height;
		record.frame_ms = def.frame_ms > 0 ? def.frame_ms : default_frame_ms;
		record.blend = def.blend.empty() ? default_blend : def.blend;
		record.frames_per_direction = def.frames_per_direction;
		record.casts_shadow = def.casts_shadow;
		record.light = def.light;
		records.push_back(std::move(record));
		total_frames += frame_count;
	}

	if (records.empty())
	{
		throw std::runtime_error("no effects packed - the recipe's 'effects' list is empty");
	}

	// A source sheet nobody named is almost always a forgotten effect - flag it (it is left unpacked).
	for (const auto& [stem, sheet] : sheets)
	{
		if (!referenced_sheets.contains(stem))
		{
			log::warning("source sheet '{}' has no effect in the recipe - not packed", stem);
		}
	}

	// effects.json: one record per effect, sorted by id for a stable, diff-friendly manifest.
	std::sort(records.begin(), records.end(),
	          [](const effect_record& a, const effect_record& b) { return a.id < b.id; });
	json effects_array = json::array();
	for (const effect_record& record : records)
	{
		json entry;
		entry["id"] = record.id;
		entry["sheet"] = record.sheet;
		entry["frames"] = record.frame_count;
		entry["frame_ms"] = record.frame_ms;
		entry["blend"] = record.blend;
		entry["width"] = record.width;
		entry["height"] = record.height;
		if (record.frames_per_direction > 0) // opt-in: only directional effects carry it
		{
			entry["frames_per_direction"] = record.frames_per_direction;
		}
		if (record.casts_shadow)
		{
			entry["shadow"] = true;
		}
		if (!record.light.is_null())
		{
			entry["light"] = record.light;
		}
		effects_array.push_back(std::move(entry));
	}
	json manifest_doc;
	manifest_doc["effects"] = std::move(effects_array);

	// Embed the manifest as a DATA entry (default/monostate meta) inside the archive - no side-car.
	const std::string text = manifest_doc.dump(2) + "\n";
	hb::hba::entry manifest_entry;
	manifest_entry.path = manifest_path;
	manifest_entry.raw.assign(text.begin(), text.end());
	manifest_entry.compress = true;
	archive.put(std::move(manifest_entry));

	// Embed any authored companion data files as data entries too (e.g. data/spells.json - the client keeps
	// NO loose JSON, so authored config rides inside the archive). Each { "path", "src" } reads src (relative
	// to root) and packs it at the archive path. Kept with the effects because spells compose effect blocks.
	for (const json& item : block.value("data_files", json::array()))
	{
		const std::string entry_path = item.at("path").get<std::string>();
		const fs::path src = root / item.at("src").get<std::string>();
		if (!fs::is_regular_file(src))
		{
			throw std::runtime_error("effect_sheets data_file not found: " + src.string());
		}
		const std::string body = read_text(src);
		hb::hba::entry data_entry;
		data_entry.path = entry_path;
		data_entry.raw.assign(body.begin(), body.end());
		data_entry.compress = true;
		archive.put(std::move(data_entry));
		log::info("embedded data file {} <- {}", entry_path, src.string());
	}

	fs::create_directories(target.parent_path());
	log::info("packed {} effect(s) from {} pak(s), {} total frames; saving {} ({} entries incl. {})...",
	          records.size(), folder_count, total_frames, target.string(), archive.size(), manifest_path);
	archive.save(target); // compute-heavy: zstd of ~20 MB of RGBA takes a couple of minutes
	log::info("saved {} ({} entries)", target.string(), archive.size());
}

} // namespace

int main(int argc, char** argv)
{
	log::initialize("assetpack");
	try
	{
		if (argc < 2)
		{
			log::error("usage: assetpack <recipe.json>  (run from the repo root; recipe paths are cwd-relative)");
			return 2;
		}
		const fs::path recipe_path = argv[1];
		// allow_exceptions=true, ignore_comments=true: recipes and the archived manifests may carry
		// // comments. NOTE: re-serializing (dump) below does not preserve those comments - the recipe
		// is the durable provenance record, and the manifest becomes pipeline-formatted.
		const json recipe = json::parse(read_text(recipe_path), nullptr, true, true);

		const fs::path target = recipe.at("target").get<std::string>();

		// An effect_sheets recipe rebuilds the target archive WHOLESALE from the extraction tree; it
		// never opens an existing target and has no "entries" list, so handle it and return early.
		if (recipe.contains("effect_sheets"))
		{
			pack_effect_sheets(target, recipe.at("effect_sheets"));
			return 0;
		}

		const fs::path ffmpeg = recipe.value("ffmpeg", std::string("external/ffmpeg/ffmpeg.exe"));
		const fs::path scratch = recipe.value("scratch", std::string("build/assetpack"));

		hb::hba::archive archive = hb::hba::archive::open(target);
		log::info("opened {} ({} entries)", target.string(), archive.size());

		json sounds_doc;
		bool sounds_loaded = false;
		bool sounds_dirty = false;

		for (const json& item : recipe.at("entries"))
		{
			const std::string name = item.at("name").get<std::string>();

			// A packing entry has a "source" (and archive_path); a manifest-only entry omits them and
			// only tweaks the sounds.json manifest below (e.g. a gain change on an existing sound).
			if (item.contains("source"))
			{
				const fs::path source = item.at("source").get<std::string>();
				const std::string archive_path = item.at("archive_path").get<std::string>();
				const std::string convert = item.value("convert", std::string("copy"));
				const bool compress = item.value("compress", true);

				std::vector<std::uint8_t> bytes;
				if (convert == "to_ogg" || convert == "wav_to_ogg" || convert == "mp3_to_ogg")
				{
					bytes = convert_to_ogg(ffmpeg, source, item.value("quality", default_ogg_quality), scratch);
				}
				else if (convert == "copy")
				{
					bytes = read_bytes(source);
				}
				else
				{
					throw std::runtime_error("unknown convert '" + convert + "' for entry '" + name + "'");
				}

				const std::size_t byte_count = bytes.size();
				hb::hba::entry packed;
				packed.path = archive_path;
				packed.raw = std::move(bytes);
				packed.compress = compress; // false for already-compressed audio (ogg as-is)
				archive.put(std::move(packed));
				log::info("packed '{}': {} -> {} ({} bytes, {})", name, source.string(), archive_path, byte_count,
				          convert);
			}

			if (item.contains("sound"))
			{
				if (!sounds_loaded)
				{
					const hb::hba::entry* manifest = archive.find(sounds_manifest);
					if (manifest == nullptr)
					{
						throw std::runtime_error(target.string() + " has no " + sounds_manifest);
					}
					sounds_doc =
						json::parse(std::string(manifest->raw.begin(), manifest->raw.end()), nullptr, true, true);
					sounds_loaded = true;
				}
				register_sound(sounds_doc, item.at("sound"));
				sounds_dirty = true;
				log::info("registered sound '{}'", item.at("sound").at("id").get<std::string>());
			}
		}

		if (sounds_dirty)
		{
			const std::string text = sounds_doc.dump(2) + "\n";
			hb::hba::entry manifest;
			manifest.path = sounds_manifest;
			manifest.raw.assign(text.begin(), text.end());
			manifest.compress = true;
			archive.put(std::move(manifest));
			log::info("updated {} ({} sound(s))", sounds_manifest, sounds_doc.at(sounds_array_key).size());
		}

		archive.save(target);
		log::info("saved {} ({} entries)", target.string(), archive.size());
		return 0;
	}
	catch (const std::exception& error)
	{
		log::error("assetpack failed: {}", error.what());
		return 1;
	}
}
