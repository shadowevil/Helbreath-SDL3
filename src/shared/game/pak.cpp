#include "shared/game/pak.h"

#include <algorithm>
#include <bit>
#include <cstring>
#include <format>
#include <fstream>
#include <stdexcept>
#include <system_error>

namespace hb::shared::pak
{
namespace
{

// Bounds-checked cursor over an immutable byte buffer. All reads go through
// std::memcpy into trivially-copyable types, so there is no aliasing UB and a
// truncated or corrupt file can never read out of bounds.
class byte_reader
{
public:
	byte_reader(std::span<const std::uint8_t> data, std::string description)
		: m_data(data), m_description(std::move(description))
	{
	}

	void seek(std::size_t offset)
	{
		require(offset <= m_data.size(), "seek past end of file");
		m_position = offset;
	}

	void skip(std::size_t count)
	{
		seek(m_position + count);
	}

	template <typename T>
		requires std::is_trivially_copyable_v<T>
	[[nodiscard]] T read()
	{
		require(m_position + sizeof(T) <= m_data.size(), "read past end of file");
		T value{};
		std::memcpy(&value, m_data.data() + m_position, sizeof(T));
		m_position += sizeof(T);
		return value;
	}

	[[nodiscard]] std::span<const std::uint8_t> read_bytes(std::size_t count)
	{
		require(m_position + count <= m_data.size(), "read past end of file");
		auto bytes = m_data.subspan(m_position, count);
		m_position += count;
		return bytes;
	}

	[[nodiscard]] std::string read_string(std::size_t count)
	{
		auto bytes = read_bytes(count);
		return std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size());
	}

	void require(bool condition, std::string_view what) const
	{
		if (!condition)
		{
			throw std::runtime_error(std::format("{}: {}", m_description, what));
		}
	}

private:
	std::span<const std::uint8_t> m_data;
	std::string m_description;
	std::size_t m_position = 0;
};

std::vector<std::uint8_t> read_whole_file(const std::filesystem::path& path)
{
	std::ifstream file(path, std::ios::binary | std::ios::ate);
	if (!file.is_open())
	{
		throw std::runtime_error(std::format("failed to open: {}", path.string()));
	}
	const auto size = static_cast<std::size_t>(file.tellg());
	file.seekg(0, std::ios::beg);

	std::vector<std::uint8_t> data(size);
	file.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(size));
	if (file.fail())
	{
		throw std::runtime_error(std::format("failed to read: {}", path.string()));
	}
	return data;
}

constexpr std::uint8_t rotate_right(std::uint8_t value, unsigned shift)
{
	return std::rotr(value, static_cast<int>(shift));
}

} // namespace

void decrypt_bytes(std::span<std::uint8_t> data, std::string_view key, std::size_t start_offset)
{
	if (key.empty())
	{
		throw std::invalid_argument("decryption key cannot be empty");
	}

	for (std::size_t i = 0; i < data.size(); ++i)
	{
		const auto key_byte = static_cast<std::uint8_t>(key[(start_offset + i) % key.size()]);
		const unsigned rotation = key_byte % 8u;
		if (rotation != 0)
		{
			data[i] = rotate_right(data[i], rotation);
		}
		data[i] ^= key_byte;
	}
}

image_info sprite::get_image_info() const
{
	image_info info{};
	const auto& data = image_data;

	if (data.size() >= 30 && data[0] == 'B' && data[1] == 'M')
	{
		info.format = image_format::bmp;

		// BITMAPFILEHEADER (14 bytes) + BITMAPINFOHEADER: biWidth @18, biHeight @22, biBitCount @28.
		std::int32_t width = 0;
		std::int32_t height = 0;
		std::uint16_t bits_per_pixel = 0;
		std::memcpy(&width, data.data() + 18, sizeof(width));
		std::memcpy(&height, data.data() + 22, sizeof(height));
		std::memcpy(&bits_per_pixel, data.data() + 28, sizeof(bits_per_pixel));
		info.width = width;
		info.height = height < 0 ? -height : height; // negative height = top-down DIB
		info.bits_per_pixel = bits_per_pixel;
		return info;
	}

	static constexpr std::uint8_t png_magic[] = {0x89, 'P', 'N', 'G'};
	if (data.size() >= 24 && std::memcmp(data.data(), png_magic, sizeof(png_magic)) == 0)
	{
		info.format = image_format::png;

		// IHDR: big-endian width @16, height @20.
		auto read_big_endian_32 = [&](std::size_t offset)
		{
			return static_cast<std::int32_t>((data[offset] << 24) | (data[offset + 1] << 16) |
			                                 (data[offset + 2] << 8) | data[offset + 3]);
		};
		info.width = read_big_endian_32(16);
		info.height = read_big_endian_32(20);
		return info;
	}

	return info;
}

std::string_view sprite::get_image_extension() const
{
	switch (get_image_info().format)
	{
	case image_format::bmp:
		return ".bmp";
	case image_format::png:
		return ".png";
	default:
		return ".bin";
	}
}

pak_file load(const std::filesystem::path& path, std::string_view decryption_key)
{
	auto data = read_whole_file(path);

	const bool is_encrypted_extension = path.extension() == ".epak";
	if (is_encrypted_extension && decryption_key.empty())
	{
		throw std::runtime_error(std::format("{}: .epak requires a decryption key", path.string()));
	}
	if (!decryption_key.empty())
	{
		decrypt_bytes(data, decryption_key);
	}

	byte_reader reader(data, path.filename().string());

	const auto file_signature_text = reader.read_string(file_signature.size());
	reader.require(file_signature_text == file_signature, "invalid PAK file signature");
	reader.seek(file_header_size);

	const auto sprite_count = reader.read<std::uint32_t>();
	reader.require(sprite_count > 0, "PAK contains no sprites");
	reader.require(sprite_count <= max_sprites, "unreasonable sprite count (corrupt file?)");

	struct entry
	{
		std::uint32_t offset;
		std::uint32_t size;
	};
	std::vector<entry> entries(sprite_count);
	for (auto& table_entry : entries)
	{
		table_entry.offset = reader.read<std::uint32_t>();
		table_entry.size = reader.read<std::uint32_t>();
	}

	pak_file pak;
	pak.source_path = path;
	pak.sprites.reserve(sprite_count);

	for (const auto& table_entry : entries)
	{
		reader.seek(table_entry.offset);

		const auto sprite_signature_text = reader.read_string(sprite_signature.size());
		reader.require(sprite_signature_text == sprite_signature, "invalid sprite signature");
		reader.seek(table_entry.offset + sprite_header_size);

		const auto frame_count = reader.read<std::uint32_t>();
		// frame_count == 0 is a legitimate empty sprite slot - shipped data contains them
		// (original Gate.pak, prior-work broad_sword.pak). Loaders must tolerate them.
		reader.require(frame_count <= max_frames, "unreasonable frame count (corrupt file?)");

		sprite current_sprite;
		current_sprite.frames.reserve(frame_count);
		for (std::uint32_t i = 0; i < frame_count; ++i)
		{
			sprite_frame frame;
			frame.x = reader.read<std::uint16_t>();
			frame.y = reader.read<std::uint16_t>();
			frame.width = reader.read<std::uint16_t>();
			frame.height = reader.read<std::uint16_t>();
			frame.pivot_x = reader.read<std::int16_t>();
			frame.pivot_y = reader.read<std::int16_t>();
			// design_width/height are NOT stored in the pak (it is resolution-agnostic, original byte
			// layout); the client fills them in at load from its own atlas->logical density (see sprite_collection)
			current_sprite.frames.push_back(frame);
		}

		reader.skip(post_frame_padding);

		const std::size_t metadata_size =
			sprite_header_size + sizeof(std::uint32_t) + frame_count * frame_size + post_frame_padding;
		reader.require(table_entry.size >= metadata_size, "sprite entry size smaller than its metadata");
		const std::size_t image_size = table_entry.size - metadata_size;

		const auto image_bytes = reader.read_bytes(image_size);
		current_sprite.image_data.assign(image_bytes.begin(), image_bytes.end());

		pak.sprites.push_back(std::move(current_sprite));
	}

	return pak;
}

namespace
{

void append_u16(std::vector<std::uint8_t>& buffer, std::uint16_t value)
{
	buffer.push_back(static_cast<std::uint8_t>(value & 0xff));
	buffer.push_back(static_cast<std::uint8_t>(value >> 8));
}

void append_u32(std::vector<std::uint8_t>& buffer, std::uint32_t value)
{
	buffer.push_back(static_cast<std::uint8_t>(value & 0xff));
	buffer.push_back(static_cast<std::uint8_t>((value >> 8) & 0xff));
	buffer.push_back(static_cast<std::uint8_t>((value >> 16) & 0xff));
	buffer.push_back(static_cast<std::uint8_t>((value >> 24) & 0xff));
}

// Writes a little-endian u32 into a pre-reserved slot at byte offset `at` (the same layout append_u32
// emits, but patched into a fixed position rather than appended) - for backfilling the entry table.
void write_u32_at(std::vector<std::uint8_t>& buffer, std::size_t at, std::uint32_t value)
{
	buffer[at] = static_cast<std::uint8_t>(value & 0xff);
	buffer[at + 1] = static_cast<std::uint8_t>((value >> 8) & 0xff);
	buffer[at + 2] = static_cast<std::uint8_t>((value >> 16) & 0xff);
	buffer[at + 3] = static_cast<std::uint8_t>((value >> 24) & 0xff);
}

void append_signature(std::vector<std::uint8_t>& buffer, std::string_view signature, std::size_t padded_size)
{
	buffer.insert(buffer.end(), signature.begin(), signature.end());
	buffer.insert(buffer.end(), padded_size - signature.size(), 0);
}

} // namespace

void save(const pak_file& pak, const std::filesystem::path& path)
{
	if (pak.sprites.size() > max_sprites)
	{
		throw std::runtime_error(std::format("{}: sprite count {} exceeds cap {}", path.string(),
		                                     pak.sprites.size(), max_sprites));
	}

	const auto sprite_count = static_cast<std::uint32_t>(pak.sprites.size());
	std::vector<std::uint8_t> buffer;
	append_signature(buffer, file_signature, file_header_size);
	append_u32(buffer, sprite_count);

	// entry table placeholder, patched after the sprite blocks are laid down
	const std::size_t entry_table_offset = buffer.size();
	buffer.insert(buffer.end(), sprite_count * entry_size, 0);

	std::vector<std::pair<std::uint32_t, std::uint32_t>> entries;
	entries.reserve(sprite_count);
	for (const sprite& current : pak.sprites)
	{
		if (current.frames.size() > max_frames)
		{
			throw std::runtime_error(std::format("{}: frame count {} exceeds cap {}", path.string(),
			                                     current.frames.size(), max_frames));
		}
		const auto offset = static_cast<std::uint32_t>(buffer.size());
		append_signature(buffer, sprite_signature, sprite_header_size);
		append_u32(buffer, static_cast<std::uint32_t>(current.frames.size()));
		for (const sprite_frame& frame : current.frames)
		{
			// only the original 12-byte record is written (x,y,w,h + pivots); design size is a client
			// concept derived from its atlas->logical density, never stored - the pak stays resolution-agnostic
			append_u16(buffer, frame.x);
			append_u16(buffer, frame.y);
			append_u16(buffer, frame.width);
			append_u16(buffer, frame.height);
			append_u16(buffer, static_cast<std::uint16_t>(frame.pivot_x));
			append_u16(buffer, static_cast<std::uint16_t>(frame.pivot_y));
		}
		buffer.insert(buffer.end(), post_frame_padding, 0);
		buffer.insert(buffer.end(), current.image_data.begin(), current.image_data.end());
		entries.emplace_back(offset, static_cast<std::uint32_t>(buffer.size()) - offset);
	}

	for (std::size_t i = 0; i < entries.size(); ++i)
	{
		const std::size_t slot = entry_table_offset + i * entry_size;
		const auto [offset, size] = entries[i];
		write_u32_at(buffer, slot, offset);
		write_u32_at(buffer, slot + sizeof(std::uint32_t), size);
	}

	std::ofstream file(path, std::ios::binary | std::ios::trunc);
	if (!file.is_open())
	{
		throw std::runtime_error(std::format("failed to open for writing: {}", path.string()));
	}
	file.write(reinterpret_cast<const char*>(buffer.data()), static_cast<std::streamsize>(buffer.size()));
	if (file.fail())
	{
		throw std::runtime_error(std::format("failed to write: {}", path.string()));
	}
}

pak_file load_split(const std::filesystem::path& base_path, std::string_view decryption_key)
{
	const std::filesystem::path dir = base_path.parent_path();
	const std::string stem = base_path.stem().string();
	const std::string ext = base_path.extension().string();
	pak_file merged;
	bool found_any = false;
	for (int part = 1;; ++part)
	{
		const std::filesystem::path part_path = dir / (stem + std::to_string(part) + ext);
		if (!std::filesystem::exists(part_path))
		{
			break;
		}
		pak_file loaded = load(part_path, decryption_key);
		if (!found_any)
		{
			merged.source_path = part_path;
			found_any = true;
		}
		for (sprite& current : loaded.sprites)
		{
			merged.sprites.push_back(std::move(current));
		}
	}
	if (!found_any)
	{
		return load(base_path, decryption_key); // no numbered parts - a single un-split pak
	}
	return merged;
}

std::size_t save_split(const pak_file& pak, const std::filesystem::path& base_path, std::size_t cap_bytes)
{
	// the on-disk cost a sprite contributes (its entry-table slot + header + frames + padding + image)
	const auto sprite_cost = [](const sprite& current) -> std::size_t
	{
		return entry_size + sprite_header_size + sizeof(std::uint32_t) +
		       current.frames.size() * frame_size + post_frame_padding + current.image_data.size();
	};
	const std::size_t fixed = file_header_size + sizeof(std::uint32_t); // header + sprite count
	std::size_t payload = 0;
	for (const sprite& current : pak.sprites)
	{
		payload += sprite_cost(current);
	}
	const std::size_t usable = (cap_bytes > fixed) ? (cap_bytes - fixed) : 1;
	const std::size_t parts = std::max<std::size_t>(1, (payload + usable - 1) / usable);
	const std::size_t target = std::max<std::size_t>(1, (payload + parts - 1) / parts);

	const std::filesystem::path dir = base_path.parent_path();
	const std::string stem = base_path.stem().string();
	const std::string ext = base_path.extension().string();

	std::size_t index = 0;
	for (std::size_t part = 1; part <= parts; ++part)
	{
		pak_file chunk;
		std::size_t chunk_bytes = 0;
		const bool last = (part == parts);
		while (index < pak.sprites.size())
		{
			// the last part absorbs everything remaining; earlier parts fill to the even target
			if (!last && !chunk.sprites.empty() &&
			    chunk_bytes + sprite_cost(pak.sprites[index]) > target)
			{
				break;
			}
			chunk_bytes += sprite_cost(pak.sprites[index]);
			chunk.sprites.push_back(pak.sprites[index]);
			++index;
		}
		const std::filesystem::path part_path = dir / (stem + std::to_string(part) + ext);
		chunk.source_path = part_path;
		save(chunk, part_path);
	}

	// drop a stale single base_path and any higher-numbered parts left by a previous, larger split
	std::error_code ec;
	std::filesystem::remove(base_path, ec);
	for (std::size_t extra = parts + 1;; ++extra)
	{
		const std::filesystem::path part_path = dir / (stem + std::to_string(extra) + ext);
		if (!std::filesystem::exists(part_path))
		{
			break;
		}
		std::filesystem::remove(part_path, ec);
	}
	return parts;
}

} // namespace hb::shared::pak
