#pragma once

#include "shared/util/claude_testing.h"
#include "shared/util/log.h"

#include <filesystem>
#include <fstream>
#include <string_view>

#ifdef DEF_CLAUDE_TESTING

namespace hb::shared::util
{

	// THE ONE SELF-TEST REPORTER for every `--self-test` body, called like the lambda it replaced: check(cond, "what").
	// The `self-test ok:` / `self-test FAIL:` prefixes are a CONTRACT that world_self_test_verify.ps1 counts.
	class self_test_checks
	{
	public:
		void operator()(bool condition, std::string_view what)
		{
			if (condition)
			{
				hb::log::info("self-test ok: {}", what);
			}
			else
			{
				hb::log::error("self-test FAIL: {}", what);
				m_ok = false;
			}
		}

		[[nodiscard]] bool ok() const
		{
			return m_ok;
		}

	private:
		bool m_ok = true;
	};

	// Writes `text` over `file`: the config files a self-test saves and then reads back.
	inline void write_test_file(const std::filesystem::path& file, std::string_view text)
	{
		std::ofstream out(file, std::ios::binary | std::ios::trunc);
		out << text;
	}

} // namespace hb::shared::util

#endif // DEF_CLAUDE_TESTING
