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
// This is a BUILD/dev tool, not shipped in the game; it consumes the vendored hb::hba library.

#include "hba/archive.h"

#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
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
