#pragma once

#include "shared/game/map_file.h"

#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace hb::shared::game
{

	// Indexes compiled maps by the internal name in each header (file names never matter); a duplicate internal
	// name is fatal by design (.claude/design/decisions.md).
	class map_repository
	{
	public:
		// Scans a directory for *.map and indexes them; throws std::runtime_error on a duplicate internal name, and a
		// missing directory yields an empty repository (logged).
		void scan(const std::filesystem::path& directory);

		[[nodiscard]] bool contains(std::string_view internal_name) const;

		// Path for an internal name, or nullptr if unknown.
		[[nodiscard]] const std::filesystem::path* path_of(std::string_view internal_name) const;

		// Loads the full map for an internal name. Throws if the name is unknown or the file
		// fails to parse.
		[[nodiscard]] map_data load(std::string_view internal_name) const;

		[[nodiscard]] std::size_t size() const { return m_by_name.size(); }

		[[nodiscard]] std::vector<std::string> names() const;

	private:
		struct entry
		{
			std::filesystem::path path;
			int width = 0;
			int height = 0;
			std::uint64_t content_hash = 0;
		};

		[[nodiscard]] static std::string lowercase_extension(const std::filesystem::path& path);

		std::map<std::string, entry, std::less<>> m_by_name;
	};

} // namespace hb::shared::game
