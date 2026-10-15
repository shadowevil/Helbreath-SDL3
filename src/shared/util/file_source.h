#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace hb::shared::util
{

	// Where a loose file is read from (HB-0568). The default is the disk; a host (the single-exe demo) installs a
	// reader, and a read tries it first and the disk second, so a file the host does not hold still comes from disk.
	// Reads only: writes always go to disk. Install before any thread reads; the hooks are not locked.
	namespace file_source
	{

		using bytes = std::vector<std::uint8_t>;
		// The file's bytes, or nullopt when the host does not hold it.
		using reader_hook = std::function<std::optional<bytes>(const std::filesystem::path& path)>;
		// The files directly inside `directory` that the host holds; empty when it holds none there.
		using lister_hook = std::function<std::vector<std::filesystem::path>(const std::filesystem::path& directory)>;

		void set_reader(reader_hook reader); // an empty hook restores the disk-only default
		void set_lister(lister_hook lister);

		[[nodiscard]] std::optional<bytes> read(const std::filesystem::path& path);
		[[nodiscard]] std::optional<std::string> read_text(const std::filesystem::path& path);
		[[nodiscard]] bool exists(const std::filesystem::path& path);
		// The host's files in `directory` plus the disk's, each path once.
		[[nodiscard]] std::vector<std::filesystem::path> list(const std::filesystem::path& directory);

	} // namespace file_source

} // namespace hb::shared::util
