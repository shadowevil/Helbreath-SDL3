#pragma once

#include "shared/util/version.h"

#include <cstdint>
#include <format>
#include <string_view>
#include <utility>

namespace hb
{

	// Central logger - the only sanctioned output channel (.claude/docs/coding_standards.md, Logging).
	// Writes to the console (when one is present) and to <application>.log in the working
	// directory. Unhandled crashes are captured to runtime_error.log in the working directory,
	// via report_crash() and an installed std::terminate handler.
	//
	// Call style mirrors std::format directly:
	//   log::info("loaded {} sprites from {}", count, name);
	//   log::error("connection lost: {}", reason);
	class log
	{
	public:
		enum class level : std::uint8_t
		{
			debug,
			info,
			warning,
			error,
		};

		log(const log&) = delete;
		log& operator=(const log&) = delete;

		// Opens <application_name>.log in the working directory (truncated each run) and
		// installs the terminate handler. Call first thing in main(); logging before this
		// still works but reaches the console only. built_component names which release a crash
		// report should quote - the components are versioned separately
		// (.claude/docs/versioning/release_versioning.md).
		static void initialize(std::string_view application_name, shared::component built_component);

		template <typename... Args>
		static void debug(std::format_string<Args...> format, Args&&... args)
		{
			write(level::debug, std::format(format, std::forward<Args>(args)...));
		}

		template <typename... Args>
		static void info(std::format_string<Args...> format, Args&&... args)
		{
			write(level::info, std::format(format, std::forward<Args>(args)...));
		}

		template <typename... Args>
		static void warning(std::format_string<Args...> format, Args&&... args)
		{
			write(level::warning, std::format(format, std::forward<Args>(args)...));
		}

		template <typename... Args>
		static void error(std::format_string<Args...> format, Args&&... args)
		{
			write(level::error, std::format(format, std::forward<Args>(args)...));
		}

		// Writes runtime_error.log in the working directory and logs at error level.
		// Called by entry-point catch blocks and the terminate handler.
		static void report_crash(std::string_view what);

		// A log observer: called for every line that passes the level filter, so something can carry
		// log output somewhere else. The client's agent bridge registers one to fold warnings and
		// errors into its event journal (.claude/design/plans/completed/agent_bridge_streaming.md); nothing else
		// observes today. A raw pointer pair rather than std::function so an unset observer costs one
		// null test and the header stays free of <functional>.
		//
		// Two properties an observer must be written against:
		//  - it runs with the logger's own lock RELEASED, so observing does not deadlock the logger,
		//    but an observer that logs a level it observes still recurses forever - do not log from it;
		//  - it may be called from ANY thread, because any thread may log. A single-threaded consumer
		//    (the bridge journal is main-thread) must stage the line under its own lock and drain it
		//    where it belongs.
		using observer_fn = void (*)(void* context, level entry_level, std::string_view message);

		// Installs (or with a null observer, removes) the observer. One at a time: a second call
		// replaces the first, so a consumer that installs one owns the slot.
		//
		// Removal is not a barrier: because the observer is invoked with the lock released, a call
		// already in flight on another thread can still land just after set_observer(nullptr, ...)
		// returns. An observer whose context has a shorter life than the process must therefore
		// outlive its own deregistration - clear the observer, then keep the context alive.
		static void set_observer(observer_fn observer, void* context);

	private:
		log() = default;

		static log& get();
		static void write(level entry_level, std::string_view message);
	};

} // namespace hb
