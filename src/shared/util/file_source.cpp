#include "shared/util/file_source.h"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <system_error>
#include <utility>

namespace hb::shared::util::file_source
{

	namespace
	{

		reader_hook& reader_slot()
		{
			static reader_hook hook;
			return hook;
		}

		lister_hook& lister_slot()
		{
			static lister_hook hook;
			return hook;
		}

		[[nodiscard]] std::optional<bytes> read_disk(const std::filesystem::path& path)
		{
			std::ifstream in(path, std::ios::binary);
			if (!in)
			{
				return std::nullopt;
			}
			return bytes(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
		}

	} // namespace

	void set_reader(reader_hook reader)
	{
		reader_slot() = std::move(reader);
	}

	void set_lister(lister_hook lister)
	{
		lister_slot() = std::move(lister);
	}

	std::optional<bytes> read(const std::filesystem::path& path)
	{
		if (const reader_hook& hook = reader_slot(); hook)
		{
			if (std::optional<bytes> held = hook(path); held.has_value())
			{
				return held;
			}
		}
		return read_disk(path);
	}

	std::optional<std::string> read_text(const std::filesystem::path& path)
	{
		const std::optional<bytes> data = read(path);
		if (!data.has_value())
		{
			return std::nullopt;
		}
		return std::string(data->begin(), data->end());
	}

	bool exists(const std::filesystem::path& path)
	{
		if (const reader_hook& hook = reader_slot(); hook && hook(path).has_value())
		{
			return true;
		}
		std::error_code code;
		return std::filesystem::exists(path, code);
	}

	std::vector<std::filesystem::path> list(const std::filesystem::path& directory)
	{
		std::vector<std::filesystem::path> found;
		if (const lister_hook& hook = lister_slot(); hook)
		{
			found = hook(directory);
		}
		std::error_code code;
		if (std::filesystem::is_directory(directory, code))
		{
			// Throws on an I/O or permission error mid-walk, as the map scan always did: boot fails loudly.
			for (const auto& item : std::filesystem::directory_iterator(directory))
			{
				if (item.is_regular_file() && std::ranges::find(found, item.path()) == found.end())
				{
					found.push_back(item.path());
				}
			}
		}
		return found;
	}

} // namespace hb::shared::util::file_source
