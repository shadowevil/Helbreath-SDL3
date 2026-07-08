#pragma once

#include "shared/util/claude_testing.h"

#ifdef DEF_CLAUDE_TESTING

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client::autotest
{

// Splits "a,b,c" into {"a", "b", "c"} (empty fields preserved) - the shape every
// --start-screen <screen>-test:... spec uses for its argument list.
inline std::vector<std::string> split_csv(const std::string& text)
{
	std::vector<std::string> parts;
	std::string current;
	for (const char character : text)
	{
		if (character == ',')
		{
			parts.push_back(current);
			current.clear();
		}
		else
		{
			current.push_back(character);
		}
	}
	parts.push_back(current);
	return parts;
}

// One letter-keyed value of a spec like "g1s2h3": the key selects the target,
// the digits that follow accumulate into it (a bare key sets it to 0).
struct letter_target
{
	char key;
	int* value;
};

inline void parse_letter_spec(std::string_view spec, std::span<const letter_target> targets)
{
	int* current = nullptr;
	for (const char character : spec)
	{
		bool is_key = false;
		for (const letter_target& target : targets)
		{
			if (target.key == character)
			{
				current = target.value;
				*current = 0;
				is_key = true;
				break;
			}
		}
		if (!is_key && current != nullptr && character >= '0' && character <= '9')
		{
			*current = *current * 10 + (character - '0');
		}
	}
}

} // namespace hb::client::autotest

#endif // DEF_CLAUDE_TESTING
