#include "vault.h"

#include "vault_key_generated.h"

#include "asset_archives.h"

#include "shared/util/file_source.h"
#include "shared/util/log.h"

#include <hba/archive.h>

#include <algorithm>
#include <cctype>
#include <exception>
#include <filesystem>
#include <memory>
#include <string>

namespace hb::demo::vault
{

	namespace
	{
		// The demo's own files sit under this folder of content.hba.
		constexpr std::string_view content_folder = "content/";

		std::unique_ptr<hb::hba::archive>& opened()
		{
			static std::unique_ptr<hb::hba::archive> archive;
			return archive;
		}

		// A path as content.hba names it: relative to the exe's folder (the working directory), '/'-separated,
		// lower case, as the archive stores its paths.
		[[nodiscard]] std::string entry_name(const std::filesystem::path& path)
		{
			std::filesystem::path relative = path;
			if (path.is_absolute())
			{
				std::error_code ignored;
				relative = std::filesystem::relative(path, std::filesystem::current_path(), ignored);
			}
			std::string name = relative.lexically_normal().generic_string();
			std::ranges::transform(name, name.begin(), [](char c)
			                       { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
			if (name.starts_with("./"))
			{
				name.erase(0, 2);
			}
			return name;
		}

		[[nodiscard]] std::optional<std::vector<std::uint8_t>> read_entry(const std::string& name)
		{
			const std::unique_ptr<hb::hba::archive>& archive = opened();
			if (!archive || archive->find(name) == nullptr)
			{
				return std::nullopt;
			}
			try
			{
				return archive->materialize(name);
			}
			catch (const std::exception& error)
			{
				hb::log::error("vault: {} in {} cannot be read: {}", name, content_archive, error.what());
				return std::nullopt;
			}
		}

		// The vault's files directly inside `directory`, named as the caller named the directory.
		[[nodiscard]] std::vector<std::filesystem::path> list_entries(const std::filesystem::path& directory)
		{
			std::vector<std::filesystem::path> found;
			const std::unique_ptr<hb::hba::archive>& archive = opened();
			if (!archive)
			{
				return found;
			}
			std::string prefix = entry_name(directory);
			if (!prefix.empty() && !prefix.ends_with('/'))
			{
				prefix.push_back('/');
			}
			for (const hb::hba::entry* item : archive->entries())
			{
				const std::string_view path = item->path;
				if (path.starts_with(prefix) && path.find('/', prefix.size()) == std::string_view::npos)
				{
					found.push_back(directory / std::string(path.substr(prefix.size())));
				}
			}
			return found;
		}
	}

	std::span<const std::uint8_t> key()
	{
		return generated::key;
	}

	bool install()
	{
		hb::client::asset_archives::set_mount_key(key());
		try
		{
			opened() = std::make_unique<hb::hba::archive>(
				hb::hba::archive::mount(std::filesystem::path(content_archive), key()));
		}
		catch (const std::exception& error)
		{
			hb::log::error("vault: {} cannot be opened: {}", content_archive, error.what());
			return false;
		}
		namespace file_source = hb::shared::util::file_source;
		file_source::set_reader([](const std::filesystem::path& path) { return read_entry(entry_name(path)); });
		file_source::set_lister([](const std::filesystem::path& directory) { return list_entries(directory); });
		return true;
	}

	std::optional<std::vector<std::uint8_t>> read_content(std::string_view entry)
	{
		std::optional<std::vector<std::uint8_t>> bytes = read_entry(std::string(content_folder) + std::string(entry));
		if (!bytes)
		{
			hb::log::error("vault: {} holds no {}{}", content_archive, content_folder, entry);
		}
		return bytes;
	}

} // namespace hb::demo::vault
