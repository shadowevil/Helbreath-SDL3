#include "shared/util/precise_sleep.h"

#include "shared/util/log.h"

#include <cstdint>
#include <thread>

#ifdef _WIN32
#include <windows.h>

#include <mmsystem.h> // timeBeginPeriod/timeEndPeriod (fallback path only)

// Link dependency winmm.lib (timeBeginPeriod/timeEndPeriod) is declared by consuming application
// vcxprojs, never via #pragma comment (MSVC-only; link deps belong in build files - coding
// standards). CreateWaitableTimerExW/SetWaitableTimer/WaitForSingleObject resolve through
// kernel32.lib, already linked into every Windows executable by default.

namespace hb::shared::util
{
	namespace
	{

		constexpr std::int64_t hundred_ns_per_second = 10'000'000LL;

		// The fallback timer resolution: as fine as timeBeginPeriod/timeEndPeriod can ask for (their floor is
		// 1 ms), matching the accuracy precise_sleep_until promises when the high-resolution waitable timer is
		// unavailable.
		constexpr UINT timer_resolution_ms = 1;

		// One waitable timer per thread that calls precise_sleep_until, so the hot poll/tick loops
		// (2-50 ms cadence) reuse a single kernel handle instead of creating and destroying one every call.
		class thread_timer
		{
		public:
			thread_timer()
			{
				// CREATE_WAITABLE_TIMER_HIGH_RESOLUTION (Windows 10 1803+) gives sub-millisecond wakeups.
				// Older systems reject the flag - CreateWaitableTimerExW fails - so retry without it and let
				// the caller raise the global timer resolution instead (see timer_resolution_guard below).
				m_handle = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
				                                  TIMER_ALL_ACCESS);
				if (m_handle != nullptr)
				{
					m_high_resolution = true;
					return;
				}

				m_handle = CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS);
				if (m_handle == nullptr)
				{
					log::warning("precise_sleep: CreateWaitableTimerExW failed (error {})", GetLastError());
				}
			}

			~thread_timer()
			{
				if (m_handle != nullptr)
				{
					CloseHandle(m_handle);
				}
			}

			thread_timer(const thread_timer&) = delete;
			thread_timer& operator=(const thread_timer&) = delete;

			[[nodiscard]] bool is_high_resolution() const
			{
				return m_high_resolution;
			}

			// Blocks until `delay_100ns` (a positive duration, in 100 ns units) elapses. Returns false if
			// the timer is unavailable or arming/waiting on it fails, so the caller can fall back.
			[[nodiscard]] bool wait_for(std::int64_t delay_100ns) const
			{
				if (m_handle == nullptr)
				{
					return false;
				}
				LARGE_INTEGER due_time;
				due_time.QuadPart = -delay_100ns; // negative = relative to now
				if (!SetWaitableTimer(m_handle, &due_time, 0, nullptr, nullptr, FALSE))
				{
					return false;
				}
				return WaitForSingleObject(m_handle, INFINITE) == WAIT_OBJECT_0;
			}

		private:
			HANDLE m_handle = nullptr;
			bool m_high_resolution = false;
		};

		// Raises the process-wide timer resolution to 1 ms - the fallback for a system that rejected
		// CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, since a plain waitable timer (and Sleep) both still wake
		// only on the system timer interrupt period. Constructed at most once per process, the first time
		// a thread's timer comes up without the high-resolution flag; a machine where every caller gets
		// the flag never touches this at all. Restored (timeEndPeriod) when process statics unwind, so no
		// global state survives past the process - never left elevated.
		class timer_resolution_guard
		{
		public:
			timer_resolution_guard()
			{
				m_active = timeBeginPeriod(timer_resolution_ms) == TIMERR_NOERROR;
				if (!m_active)
				{
					log::warning("precise_sleep: timeBeginPeriod({}) failed - sleep falls back to default granularity",
					             timer_resolution_ms);
				}
			}

			~timer_resolution_guard()
			{
				if (m_active)
				{
					timeEndPeriod(timer_resolution_ms);
				}
			}

			timer_resolution_guard(const timer_resolution_guard&) = delete;
			timer_resolution_guard& operator=(const timer_resolution_guard&) = delete;

		private:
			bool m_active = false;
		};

	} // namespace

	void precise_sleep_until(std::chrono::steady_clock::time_point deadline)
	{
		thread_local thread_timer timer;

		const auto now = std::chrono::steady_clock::now();
		if (deadline <= now)
		{
			return;
		}

		if (!timer.is_high_resolution())
		{
			// Magic-static: constructed on first use by whichever thread gets here first, destroyed with
			// the rest of this translation unit's statics at process exit.
			static const timer_resolution_guard resolution_guard;
		}

		const auto remaining_100ns =
			std::chrono::duration_cast<std::chrono::duration<std::int64_t, std::ratio<1, hundred_ns_per_second>>>(
				deadline - now)
				.count();
		if (timer.wait_for(remaining_100ns))
		{
			return;
		}

		// Timer unavailable (arm or wait failed) - fall back to the standard sleep, which still
		// benefits from whatever timer resolution is currently in effect.
		std::this_thread::sleep_until(deadline);
	}

} // namespace hb::shared::util

#else // !_WIN32

namespace hb::shared::util
{

	void precise_sleep_until(std::chrono::steady_clock::time_point deadline)
	{
		std::this_thread::sleep_until(deadline);
	}

} // namespace hb::shared::util

#endif
