#pragma once

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace hb::shared::pak
{

// On-disk layout of a Helbreath sprite .pak file (reference: user's PAKLibC / PAKLib).
// The remake keeps this container for its own rebuilt assets (PNG payloads):
//
//   [file header]    17-byte signature "<Pak file header>" + 3 bytes padding
//   [sprite count]   uint32
//   [entry table]    sprite_count x { uint32 offset; uint32 size; }
//   per sprite, at entry.offset:
//     [sprite header] 20-byte signature "<Sprite File Header>" + 80 bytes padding
//     [frame count]   uint32 (0 = legitimate empty slot)
//     [frames]        frame_count x { u16 x, y, w, h; i16 pivot_x, pivot_y; }
//     [padding]       4 bytes
//     [image data]    entry.size minus everything above - an embedded image file
//                     (BMP in the original game data, PNG in the remastered/new sets)
//
// .epak files use the same layout encrypted with an offset-aware rotate+XOR keystream.

inline constexpr std::string_view file_signature = "<Pak file header>";
inline constexpr std::string_view sprite_signature = "<Sprite File Header>";
inline constexpr std::size_t file_header_size = 20;    // 17-byte signature + 3 padding
inline constexpr std::size_t sprite_header_size = 100; // 20-byte signature + 80 padding
inline constexpr std::size_t entry_size = 8;           // uint32 offset + uint32 size
inline constexpr std::size_t frame_size = 12;
inline constexpr std::size_t post_frame_padding = 4;

// Sanity caps carried over from the reference implementation.
inline constexpr std::uint32_t max_sprites = 1500;
inline constexpr std::uint32_t max_frames = 1000;

struct sprite_frame
{
	std::uint16_t x = 0;
	std::uint16_t y = 0;
	std::uint16_t width = 0; // ATLAS sample rect (the on-disk 12-byte frame record)
	std::uint16_t height = 0;
	std::int16_t pivot_x = 0;
	std::int16_t pivot_y = 0;
	// LOGICAL layout size: the on-screen footprint of this frame, SMALLER than the atlas rect when the art
	// was baked HD (a denser atlas sampled into a design-sized destination). 0 means "unset" -> treat as
	// == atlas. NOT stored in the pak (it stays resolution-agnostic, original byte layout): the CLIENT
	// fills it in at load as atlas / its UI bake-density (sprite_collection::load_pak). Pure-art tools and
	// the world paks never set it (design == atlas, 1:1).
	std::uint16_t design_width = 0;
	std::uint16_t design_height = 0;

	// LOGICAL on-screen size for layout + draw destinations: the design size when baked HD, else the
	// atlas size. Layout MUST measure with these (never the raw atlas width/height) so HD-baked chrome
	// keeps the same footprint as its 1x equivalent. This is the single home of the design/atlas fallback.
	[[nodiscard]] std::uint16_t logical_width() const
	{
		return design_width != 0 ? design_width : width;
	}

	[[nodiscard]] std::uint16_t logical_height() const
	{
		return design_height != 0 ? design_height : height;
	}
};

enum class image_format : std::uint8_t
{
	bmp,
	png,
	unknown,
};

struct image_info
{
	image_format format = image_format::unknown;
	std::int32_t width = 0;
	std::int32_t height = 0;
	std::int32_t bits_per_pixel = 0; // BMP only; 0 when unknown
};

struct sprite
{
	std::vector<sprite_frame> frames;
	std::vector<std::uint8_t> image_data;

	[[nodiscard]] image_info get_image_info() const;
	[[nodiscard]] std::string_view get_image_extension() const;
};

struct pak_file
{
	std::filesystem::path source_path;
	std::vector<sprite> sprites;
};

// Loads a .pak (or .epak when a key is supplied / the extension says so).
// Throws std::runtime_error with a descriptive message on malformed input.
[[nodiscard]] pak_file load(const std::filesystem::path& path, std::string_view decryption_key = {});

// Writes a pak in the exact on-disk layout above. Throws on IO failure or cap violation.
void save(const pak_file& pak, const std::filesystem::path& path);

// Loads a pak that save_split wrote as <stem>1.pak, <stem>2.pak, ... in base_path's directory,
// concatenating the parts in order so global sprite indices are preserved. Falls back to a single
// un-split pak at base_path when no numbered parts exist. Throws on malformed input / nothing found.
[[nodiscard]] pak_file load_split(const std::filesystem::path& base_path, std::string_view decryption_key = {});

// Writes a pak split across <stem>1.pak, <stem>2.pak, ... in base_path's directory, partitioning the
// sprites in order so each part stays under cap_bytes and the parts are roughly even (so the parts
// concatenate back to the original sprite sequence - used to keep a large pak under host file-size
// limits). Removes a stale single base_path and any leftover higher-numbered parts. Returns the count.
std::size_t save_split(const pak_file& pak, const std::filesystem::path& base_path, std::size_t cap_bytes);

// Offset-aware rotate+XOR keystream used by .epak files (port of PAKLib's Encryption).
void decrypt_bytes(std::span<std::uint8_t> data, std::string_view key, std::size_t start_offset = 0);

} // namespace hb::shared::pak
