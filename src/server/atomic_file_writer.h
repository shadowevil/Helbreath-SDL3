#pragma once

#include <condition_variable>
#include <filesystem>
#include <functional>
#include <mutex>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

// THE FILE WRITER THREAD (lifted from script_state, HB-0794): a queue of file jobs run in order on one jthread, so
// the tick never waits on a disk. A whole-file write lands as a scratch file renamed over the old one, so a crash
// mid-write leaves the last good file. Used by the script state files and the player statistics.

namespace hb::server
{

	class atomic_file_writer
	{
	public:
		// `label` starts every log line ("scripts", "statistics").
		explicit atomic_file_writer(std::string label);
		~atomic_file_writer();
		atomic_file_writer(const atomic_file_writer&) = delete;
		atomic_file_writer& operator=(const atomic_file_writer&) = delete;
		atomic_file_writer(atomic_file_writer&&) = delete;
		atomic_file_writer& operator=(atomic_file_writer&&) = delete;

		// --- queued (any thread), run in queue order ---
		// Replaces `file` whole with `content`; a failure logs and keeps the last good file.
		void write(std::filesystem::path file, std::string content);
		// Deletes `file`; a missing file is no fault.
		void remove(std::filesystem::path file);
		// Any other file work, in the same order as the writes around it.
		void post(std::function<void()> job);
		// Blocks until every job queued so far has run.
		void drain();

		// The write itself, on the calling thread (a posted job uses it): false, logged, when the file stays as it was.
		bool replace_now(const std::filesystem::path& file, std::string_view content) const;
		// The delete itself, on the calling thread: false, logged, when it failed.
		bool remove_now(const std::filesystem::path& file) const;

	private:
		void writer_loop(std::stop_token stop);

		std::string m_label;
		std::mutex m_mutex;
		std::condition_variable_any m_wake;
		std::condition_variable m_idle;
		std::vector<std::function<void()>> m_queue;
		bool m_running = false; // a batch is out of the queue and still running
		std::jthread m_thread;  // last: started after the state it reads, stopped first
	};

} // namespace hb::server
