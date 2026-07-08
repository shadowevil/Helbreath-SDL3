#pragma once

#include "layers.h"

#include <cstddef>
#include <filesystem>
#include <string>
#include <vector>

namespace hb::tools::mapedit
{

// A global, reusable library of saved stamp patterns, persisted as one JSON file in the
// editor's data area (not part of any client deploy). Patterns are reusable across every map.
class pattern_library
{
public:
	explicit pattern_library(std::filesystem::path path);

	[[nodiscard]] const std::vector<tile_pattern>& patterns() const { return m_patterns; }
	[[nodiscard]] std::size_t size() const { return m_patterns.size(); }
	[[nodiscard]] bool empty() const { return m_patterns.empty(); }

	// Adds a pattern (replacing any existing one with the same name) and saves the library.
	void add(const tile_pattern& pattern);
	// Removes the pattern at index and saves the library.
	void remove(std::size_t index);

private:
	void load();
	void save() const;

	std::filesystem::path m_path;
	std::vector<tile_pattern> m_patterns;
};

} // namespace hb::tools::mapedit
