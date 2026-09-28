#pragma once

#include "shared/game/map_file.h"

#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace hb::shared::game
{

	// Indexes compiled maps by their in-file internal name. At boot the server scans a
	// directory of .map files, reading only each header (cheap), and builds name -> path.
	// File names never matter - identity is the internal name in the header. A duplicate
	// internal name across two files is fatal by design (.claude/design/decisions.md).
	class map_repository
	{
	public:
		// Scans a directory for *.map and indexes them by internal name. Throws
		// std::runtime_error on a duplicate internal name. A missing directory yields an
		// empty repository (logged), not an error.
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

		std::map<std::string, entry, std::less<>> m_by_name;
	};

} // namespace hb::shared::game
