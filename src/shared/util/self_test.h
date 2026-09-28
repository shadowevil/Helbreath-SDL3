#pragma once

#include "shared/util/claude_testing.h"
#include "shared/util/log.h"

#include <string_view>

#ifdef DEF_CLAUDE_TESTING

namespace hb::shared::util
{

	// THE ONE SELF-TEST REPORTER, shared by every `--self-test` body in the tree (the world runtime's
	// pure-rule tests, the spell outcome validator, the cache row projection, and the world server's own
	// spawn/reservation test). Each of those used to open with its own copy of the same eleven-line
	// `[&ok]` lambda - 26 identical copies across four files - so the one thing they all agree on had 26
	// places to disagree from.
	//
	// THE TWO PREFIXES ARE A CONTRACT, NOT A LOG STYLE. `world_self_test_verify.ps1` greps the server log
	// for `self-test ok:` and `self-test FAIL:` and counts them; changing either string silently changes
	// what that script measures, and a test that stops printing is indistinguishable from one that never
	// ran. That is the reason this lives in one place.
	//
	// CALLED EXACTLY LIKE THE LAMBDA IT REPLACES - `check(condition, "what")` - so a test body reads
	// unchanged; only the declaration and the final `return` move. The running verdict comes back from
	// ok(), which is false as soon as any check has failed and never returns to true.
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

} // namespace hb::shared::util

#endif // DEF_CLAUDE_TESTING
