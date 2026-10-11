#pragma once

#include "shared/util/version.h"

#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <utility>

namespace hb
{

	// Central logger, the only sanctioned output channel: the console plus <application>.log, with crashes captured
	// to runtime_error.log. Call it like std::format - log::info("loaded {} sprites", count).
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

		// Opens <application_name>.log (truncated each run) and installs the terminate handler; call it first in main().
		// built_component names the release a crash report quotes (.claude/docs/versioning/release_versioning.md).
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

		// Lines below this level go to the log file only (default debug: the console shows everything the file does).
		// The servers raise it to info so their terminal carries only what an operator needs.
		static void set_console_level(level minimum_level);

		// Writes runtime_error.log in the working directory and logs at error level.
		// Called by entry-point catch blocks and the terminate handler.
		static void report_crash(std::string_view what);

		// A log observer, called for every line that passes the level filter (the client bridge journal uses it). It
		// runs with the lock RELEASED and on ANY thread: never log from it, and stage lines under your own lock.
		using observer_fn = void (*)(void* context, level entry_level, std::string_view message);

		// Installs (or with null, removes) the one observer. Removal is not a barrier - a call in flight may land after
		// it - so an observer's context must outlive its deregistration.
		static void set_observer(observer_fn observer, void* context);

	private:
		struct timestamps
		{
			std::string full;  // date + time, for the log file
			std::string brief; // time only, for the console
		};

		log() = default;

		static log& get();
		static void write(level entry_level, std::string_view message);

		[[nodiscard]] static std::string_view level_name(level entry_level);
		[[nodiscard]] static std::string_view level_color(level entry_level);
		[[nodiscard]] static timestamps current_timestamps();
		[[nodiscard]] static bool enable_console_colors();
		[[noreturn]] static void terminate_handler();
	};

} // namespace hb
