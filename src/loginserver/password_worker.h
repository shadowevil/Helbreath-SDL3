#pragma once

#include "shared/util/claude_testing.h"

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace hb::server::login
{

	// Most password jobs queued or running at once; past it a new one is refused so a bad-password flood cannot grow
	// the queue. 16 jobs at about 70 ms each is the longest a legitimate login can wait behind a full queue.
	inline constexpr std::size_t password_queue_limit = 16;

	// HB-0550: most of those jobs one peer address may hold at once, so one address flooding wrong passwords cannot
	// fill the queue for everyone else. Four still lets a few players behind one NAT log in together.
	inline constexpr std::size_t password_jobs_per_address_limit = 4;

	// One piece of pure hash work: nothing in it touches the database or a session.
	struct password_job
	{
		bool verify = true; // true: check `password` against `expected_hash`; false: produce a new hash
		std::string password;
		std::string salt;
		std::string expected_hash; // verify only
	};

	struct password_outcome
	{
		std::uint64_t ticket = 0;
		bool ok = false;  // verify: the password matched; hash: always true
		std::string hash; // hash only
		bool failed = false; // the job threw: neither a verdict nor a hash
	};

	// THE LOGIN SERVER'S PASSWORD WORKER: PBKDF2 (about 70 ms a call) on its own thread, so a login, a wrong password or
	// an account create never stalls the login tick. Same shape as cache_reader: the tick hands values in, takes results
	// out and never waits.
	class password_worker
	{
	public:
		// Does one job; the default runs the real PBKDF2 with `pepper`. A test passes its own to control timing.
		using compute_function = std::function<password_outcome(const password_job&)>;

		explicit password_worker(std::string pepper, std::size_t queue_limit = password_queue_limit,
		                         compute_function compute = nullptr,
		                         std::size_t per_address_limit = password_jobs_per_address_limit);
		~password_worker();

		password_worker(const password_worker&) = delete;
		password_worker& operator=(const password_worker&) = delete;

		void start();

		// --- login loop only ---
		// Queues the job under `ticket` for the peer `address`; false (nothing queued) when queue_limit jobs are already
		// pending, or that address already holds per_address_limit of them.
		[[nodiscard]] bool submit(std::uint64_t ticket, password_job job, const std::string& address);
		// Appends every finished outcome to `out`; never waits.
		void take_results(std::vector<password_outcome>& out);
		// Queued plus running.
		[[nodiscard]] std::size_t pending_count();

		// Stops and joins; queued jobs are dropped. Idempotent.
		void stop();

	private:
		struct queued_job
		{
			std::uint64_t ticket = 0;
			password_job job;
			std::string address;
		};

		void thread_main();

		std::string m_pepper;
		std::size_t m_queue_limit = 0;
		std::size_t m_per_address_limit = 0;
		compute_function m_compute;
		std::thread m_thread;

		// --- shared, under m_mutex ---
		std::mutex m_mutex;
		std::condition_variable m_wake;
		std::deque<queued_job> m_queue;
		std::vector<password_outcome> m_results;
		std::size_t m_running = 0;
		// queued plus running per peer address; an address leaves the map when its last job finishes
		std::unordered_map<std::string, std::size_t> m_per_address;
		bool m_stopping = false;
	};

#ifdef DEF_CLAUDE_TESTING
	// Correct and wrong password, queue-full and per-address refusal, and a submit that does not block.
	[[nodiscard]] bool self_test_password_worker();
#endif

} // namespace hb::server::login
