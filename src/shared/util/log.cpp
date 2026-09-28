#include "shared/util/log.h"

#include "shared/util/version.h"

#include <chrono>
#include <exception>
#include <fstream>
#include <iostream>
#include <mutex>
#include <string>

#ifdef _WIN32
#include <windows.h>
#endif

namespace hb
{
	namespace
	{

		// Debug builds log everything; release builds skip the debug level.
#ifdef _DEBUG
		constexpr log::level minimum_level = log::level::debug;
#else
		constexpr log::level minimum_level = log::level::info;
#endif

		constexpr std::string_view crash_log_file_name = "runtime_error.log";

		// ANSI color per level, applied to the level tag on console output only.
		constexpr std::string_view color_reset = "\x1b[0m";

		std::string_view level_name(log::level entry_level)
		{
			switch (entry_level)
			{
			case log::level::debug:
				return "DEBUG";
			case log::level::info:
				return "INFO";
			case log::level::warning:
				return "WARN";
			case log::level::error:
				return "ERROR";
			default:
				return "?";
			}
		}

		std::string_view level_color(log::level entry_level)
		{
			switch (entry_level)
			{
			case log::level::debug:
				return "\x1b[90m"; // gray
			case log::level::info:
				return "\x1b[32m"; // green
			case log::level::warning:
				return "\x1b[33m"; // yellow
			case log::level::error:
				return "\x1b[31m"; // red
			default:
				return "";
			}
		}

		struct timestamps
		{
			std::string full;  // date + time, for the log file
			std::string brief; // time only, for the console
		};

		timestamps current_timestamps()
		{
			const auto now = std::chrono::system_clock::now();
			try
			{
				const auto local_now =
					std::chrono::floor<std::chrono::milliseconds>(std::chrono::current_zone()->to_local(now));
				return {std::format("{:%Y-%m-%d %H:%M:%S}", local_now), std::format("{:%H:%M:%S}", local_now)};
			}
			catch (const std::exception&)
			{
				// Time-zone database unavailable - fall back to UTC rather than failing to log.
				const auto utc_now = std::chrono::floor<std::chrono::milliseconds>(now);
				return {std::format("{:%Y-%m-%d %H:%M:%S}Z", utc_now), std::format("{:%H:%M:%S}Z", utc_now)};
			}
		}

		// Enables ANSI escape processing on the attached console. Fails (returns false) when
		// output is redirected or the console is too old - we then emit plain uncolored text.
		bool enable_console_colors()
		{
#ifdef _WIN32
			bool any_enabled = false;
			for (const DWORD stream : {STD_OUTPUT_HANDLE, STD_ERROR_HANDLE})
			{
				const HANDLE handle = GetStdHandle(stream);
				DWORD mode = 0;
				if (handle != INVALID_HANDLE_VALUE && GetConsoleMode(handle, &mode))
				{
					if (SetConsoleMode(handle, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING))
					{
						any_enabled = true;
					}
				}
			}
			return any_enabled;
#else
			return true;
#endif
		}

		// State lives here rather than as class members so log.h stays free of heavy includes.
		struct logger_state
		{
			std::mutex mutex;
			std::ofstream file;
			std::string application_name;

			// The component whose release a crash report quotes - set by initialize().
			shared::component built_component = shared::component::server;
			bool console_colors = false;

			// The optional observer (log::set_observer), read under the mutex but INVOKED outside it.
			log::observer_fn observer = nullptr;
			void* observer_context = nullptr;
		};

		logger_state& get_state()
		{
			static logger_state state;
			return state;
		}

		[[noreturn]] void terminate_handler()
		{
			std::string what = "std::terminate called without an active exception";
			if (const auto current = std::current_exception())
			{
				try
				{
					std::rethrow_exception(current);
				}
				catch (const std::exception& error)
				{
					what = error.what();
				}
				catch (...)
				{
					what = "unhandled exception of unknown type";
				}
			}
			log::report_crash(what);
			std::abort();
		}

	} // namespace

	log& log::get()
	{
		static log instance;
		return instance;
	}

	void log::initialize(std::string_view application_name, shared::component built_component)
	{
		get();
		logger_state& state = get_state();
		const std::scoped_lock lock(state.mutex);

		state.application_name = application_name;
		state.built_component = built_component;
		state.file.open(std::format("{}.log", application_name), std::ios::trunc);
		state.console_colors = enable_console_colors();
		std::set_terminate(terminate_handler);
	}

	void log::write(level entry_level, std::string_view message)
	{
		if (entry_level < minimum_level)
		{
			return;
		}

		logger_state& state = get_state();

		// The observer is captured under the lock but called after it drops, so an observer is free to
		// log without deadlocking on a non-recursive mutex (log.h, set_observer).
		log::observer_fn observer = nullptr;
		void* observer_context = nullptr;
		{
			const std::scoped_lock lock(state.mutex);

			const timestamps stamp = current_timestamps();

			std::string console_line;
			if (state.console_colors)
			{
				console_line = std::format("[{}] {}[{}]{} {}", stamp.brief, level_color(entry_level),
				                           level_name(entry_level), color_reset, message);
			}
			else
			{
				console_line = std::format("[{}] [{}] {}", stamp.brief, level_name(entry_level), message);
			}

			// Console when present (a headless/GUI process without one makes these writes no-ops).
			if (entry_level >= level::warning)
			{
				std::cerr << console_line << '\n';
			}
			else
			{
				std::cout << console_line << '\n';
			}

			// Flush every line: a crash must never eat the messages leading up to it.
			if (state.file.is_open())
			{
				state.file << std::format("[{}] [{}] {}", stamp.full, level_name(entry_level), message) << std::endl;
			}

			observer = state.observer;
			observer_context = state.observer_context;
		}

		if (observer != nullptr)
		{
			observer(observer_context, entry_level, message);
		}
	}

	void log::set_observer(observer_fn observer, void* context)
	{
		logger_state& state = get_state();
		const std::scoped_lock lock(state.mutex);
		state.observer = observer;
		state.observer_context = context;
	}

	void log::report_crash(std::string_view what)
	{
		write(level::error, std::format("FATAL: {}", what));

		logger_state& state = get_state();
		const std::scoped_lock lock(state.mutex);

		std::ofstream crash_file(std::string{crash_log_file_name}, std::ios::trunc);
		crash_file << std::format("[{}] application: {}\n", current_timestamps().full,
		                          state.application_name.empty() ? "(uninitialized)" : state.application_name);
		// a crash report that cannot name the build it came from cannot be acted on
		// (.claude/docs/versioning/version_display.md)
		crash_file << std::format("version: {}\ncommit: {} ({})\n", shared::version_string(state.built_component),
		                          shared::commit_sha(), shared::source_clean() ? "clean" : "dirty");
		crash_file << what << '\n';
	}

} // namespace hb
