#pragma once

#include "shared/util/claude_testing.h"
#include "shared/util/log.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifdef DEF_CLAUDE_TESTING

namespace hb::shared::util
{

	// THE ONE SELF-TEST REPORTER for every `--self-test` body, called like the lambda it replaced: check(cond, "what").
	// The `self-test ok:` / `self-test FAIL:` prefixes are a CONTRACT that world_self_test_verify.ps1 counts. A pass is
	// log-file detail; a failure is reported in full on the terminal. Every check counts toward the process tally that
	// report_self_test_summary prints.
	class self_test_checks
	{
	public:
		void operator()(bool condition, std::string_view what)
		{
			++s_total;
			if (condition)
			{
				++s_passed;
				hb::log::debug("self-test ok: {}", what);
			}
			else
			{
				hb::log::error("self-test FAIL: {}", what);
				m_ok = false;
				const std::scoped_lock lock(s_failures_mutex);
				s_failures.emplace_back(what);
			}
		}

		[[nodiscard]] bool ok() const
		{
			return m_ok;
		}

		[[nodiscard]] static std::uint32_t passed()
		{
			return s_passed;
		}

		[[nodiscard]] static std::uint32_t total()
		{
			return s_total;
		}

		// Every FAIL line since the last call, then cleared: the bridge's self_tests command reports them per suite.
		[[nodiscard]] static std::vector<std::string> take_failures()
		{
			const std::scoped_lock lock(s_failures_mutex);
			return std::exchange(s_failures, {});
		}

	private:
		inline static std::mutex s_failures_mutex;
		inline static std::vector<std::string> s_failures;
		// Process-wide, atomic because a check may run on a worker thread.
		inline static std::atomic<std::uint32_t> s_passed = 0;
		inline static std::atomic<std::uint32_t> s_total = 0;

		bool m_ok = true;
	};

	// The one terminal line a self-test run leaves: "<subject> PASSED (N/M)" or "<subject> FAILED (N/M passed)".
	inline void report_self_test_summary(std::string_view subject)
	{
		const std::uint32_t passed = self_test_checks::passed();
		const std::uint32_t total = self_test_checks::total();
		if (passed == total)
		{
			hb::log::info("{} PASSED ({}/{})", subject, passed, total);
		}
		else
		{
			hb::log::error("{} FAILED ({}/{} passed)", subject, passed, total);
		}
	}

	// Writes `text` over `file`: the config files a self-test saves and then reads back.
	inline void write_test_file(const std::filesystem::path& file, std::string_view text)
	{
		std::ofstream out(file, std::ios::binary | std::ios::trunc);
		out << text;
	}

} // namespace hb::shared::util

#endif // DEF_CLAUDE_TESTING
