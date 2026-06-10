#include "pakformat.h"

#include <bit>
#include <cstring>
#include <format>
#include <fstream>
#include <stdexcept>

namespace hb::tools::pak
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

} // namespace hb::tools::pak
