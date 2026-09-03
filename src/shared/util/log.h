#pragma once

#include "shared/util/version.h"

#include <cstdint>
#include <format>
#include <string_view>
#include <utility>

namespace hb
{

// Central logger - the only sanctioned output channel (claude_docs/coding_standards.md, Logging).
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
	// (claude_docs/versioning/release_versioning.md).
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

private:
	log() = default;

	static log& get();
	static void write(level entry_level, std::string_view message);
};

} // namespace hb
