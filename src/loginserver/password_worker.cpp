#include "password_worker.h"

#include "shared/util/claude_testing.h"
#include "shared/util/log.h"
#include "shared/util/password.h"
#include "shared/util/self_test.h"

#include <chrono>
#include <exception>
#include <utility>

namespace hb::server::login
{

	password_worker::password_worker(std::string pepper, std::size_t queue_limit, compute_function compute,
	                                 std::size_t per_address_limit)
		: m_pepper(std::move(pepper)), m_queue_limit(queue_limit), m_per_address_limit(per_address_limit),
		  m_compute(std::move(compute))
	{
		if (!m_compute)
		{
			m_compute = [this](const password_job& job)
			{
				password_outcome outcome;
				if (job.verify)
				{
					outcome.ok = hb::shared::password::verify_password(job.password, job.salt, m_pepper, job.expected_hash);
				}
				else
				{
					outcome.ok = true;
					outcome.hash = hb::shared::password::hash_password(job.password, job.salt, m_pepper);
				}
				return outcome;
			};
		}
	}

	password_worker::~password_worker()
	{
		stop();
	}

	void password_worker::start()
	{
		m_thread = std::thread([this] { thread_main(); });
	}

	bool password_worker::submit(std::uint64_t ticket, password_job job, const std::string& address)
	{
		{
			const std::scoped_lock lock(m_mutex);
			if (m_stopping || m_queue.size() + m_running >= m_queue_limit)
			{
				return false;
			}
			std::size_t& held = m_per_address[address];
			if (held >= m_per_address_limit)
			{
				return false;
			}
			++held;
			m_queue.push_back(queued_job{ticket, std::move(job), address});
		}
		m_wake.notify_all();
		return true;
	}

	void password_worker::take_results(std::vector<password_outcome>& out)
	{
		const std::scoped_lock lock(m_mutex);
		for (password_outcome& outcome : m_results)
		{
			out.push_back(std::move(outcome));
		}
		m_results.clear();
	}

	std::size_t password_worker::pending_count()
	{
		const std::scoped_lock lock(m_mutex);
		return m_queue.size() + m_running;
	}

	void password_worker::stop()
	{
		{
			const std::scoped_lock lock(m_mutex);
			m_stopping = true;
			m_queue.clear();
			m_per_address.clear();
		}
		m_wake.notify_all();
		if (m_thread.joinable())
		{
			m_thread.join();
		}
	}

	void password_worker::thread_main()
	{
		while (true)
		{
			queued_job next;
			{
				std::unique_lock lock(m_mutex);
				m_wake.wait(lock, [this] { return m_stopping || !m_queue.empty(); });
				if (m_stopping)
				{
					return;
				}
				next = std::move(m_queue.front());
				m_queue.pop_front();
				++m_running;
			}
			password_outcome outcome;
			try
			{
				outcome = m_compute(next.job);
			}
			catch (const std::exception& failure)
			{
				log::error("password worker: a job failed: {}", failure.what());
				outcome = password_outcome{};
				outcome.failed = true;
			}
			outcome.ticket = next.ticket;
			const std::scoped_lock lock(m_mutex);
			--m_running;
			// absent after a stop cleared the map
			const auto holder = m_per_address.find(next.address);
			if (holder != m_per_address.end() && --holder->second == 0)
			{
				m_per_address.erase(holder);
			}
			m_results.push_back(std::move(outcome));
		}
	}

#ifdef DEF_CLAUDE_TESTING
	namespace
	{
		// Waits (bounded) until `count` outcomes have landed; the test's only blocking call.
		std::vector<password_outcome> wait_for_outcomes(password_worker& worker, std::size_t count)
		{
			constexpr auto give_up_after = std::chrono::seconds(10);
			constexpr auto poll_step = std::chrono::milliseconds(5);
			std::vector<password_outcome> got;
			const auto deadline = std::chrono::steady_clock::now() + give_up_after;
			while (got.size() < count && std::chrono::steady_clock::now() < deadline)
			{
				worker.take_results(got);
				std::this_thread::sleep_for(poll_step);
			}
			return got;
		}
	} // namespace

	bool self_test_password_worker()
	{
		hb::shared::util::self_test_checks check;

		constexpr std::uint64_t hash_ticket = 1;
		constexpr std::uint64_t right_ticket = 2;
		constexpr std::uint64_t wrong_ticket = 3;
		const std::string pepper = "test-pepper";
		const std::string salt = hb::shared::password::generate_salt_hex();
		const std::string address = "203.0.113.1";
		const std::string other_address = "203.0.113.2";
		const std::string third_address = "203.0.113.3";

		{
			password_worker worker(pepper);
			worker.start();
			password_job make;
			make.verify = false;
			make.password = "correct horse";
			make.salt = salt;
			check(worker.submit(hash_ticket, make, address), "password worker: a hash job is accepted");
			const std::vector<password_outcome> hashed = wait_for_outcomes(worker, 1);
			check(hashed.size() == 1 && hashed[0].ticket == hash_ticket && hashed[0].ok && !hashed[0].hash.empty(),
			      "password worker: the hash job comes back under its own ticket with a hash");
			const std::string stored = hashed.empty() ? std::string{} : hashed[0].hash;
			check(stored == hb::shared::password::hash_password("correct horse", salt, pepper),
			      "password worker: the hash equals the inline hash (same algorithm and iterations)");

			password_job right;
			right.password = "correct horse";
			right.salt = salt;
			right.expected_hash = stored;
			password_job wrong = right;
			wrong.password = "battery staple";
			check(worker.submit(right_ticket, right, address) && worker.submit(wrong_ticket, wrong, address),
			      "password worker: a verify of each is accepted");
			const std::vector<password_outcome> verdicts = wait_for_outcomes(worker, 2);
			bool right_ok = false;
			bool wrong_rejected = false;
			for (const password_outcome& outcome : verdicts)
			{
				right_ok = right_ok || (outcome.ticket == right_ticket && outcome.ok);
				wrong_rejected = wrong_rejected || (outcome.ticket == wrong_ticket && !outcome.ok);
			}
			check(verdicts.size() == 2 && right_ok, "password worker: the correct password verifies");
			check(wrong_rejected, "password worker: a wrong password is rejected");
		}

		{
			// a slow fake job: the tick must neither wait for it nor be able to over-fill the queue
			constexpr auto slow_job = std::chrono::milliseconds(150);
			constexpr std::size_t small_limit = 2;
			constexpr auto tick_budget = std::chrono::milliseconds(40);
			password_worker worker(pepper, small_limit,
			                       [slow_job](const password_job&)
			                       {
				                       std::this_thread::sleep_for(slow_job);
				                       password_outcome outcome;
				                       outcome.ok = true;
				                       return outcome;
			                       });
			worker.start();
			std::vector<password_outcome> now_ready;
			const auto before = std::chrono::steady_clock::now();
			const bool first = worker.submit(1, password_job{}, address);
			worker.take_results(now_ready);
			const auto spent = std::chrono::steady_clock::now() - before;
			check(first && now_ready.empty() && spent < tick_budget,
			      "password worker: submit and take return at once while a 150 ms job runs (the tick does not block)");
			// a third address, so the refusal below is the queue limit and not the per-address one
			const bool second = worker.submit(2, password_job{}, other_address);
			const bool third = worker.submit(3, password_job{}, third_address);
			check(second && !third, "password worker: past the queue limit a new job is refused");
			check(worker.pending_count() == small_limit, "password worker: pending counts queued plus running");
			const std::vector<password_outcome> drained = wait_for_outcomes(worker, small_limit);
			check(drained.size() == small_limit && worker.pending_count() == 0,
			      "password worker: the accepted jobs finish and the queue empties");
			check(worker.submit(4, password_job{}, address),
			      "password worker: a job is accepted again once the queue has room");
			worker.stop();
		}

		{
			// HB-0550: one address flooding cannot take the whole queue; another address still gets in
			constexpr auto slow_job = std::chrono::milliseconds(100);
			constexpr std::size_t queue_room = 8;
			constexpr std::size_t per_address = 2;
			password_worker worker(pepper, queue_room,
			                       [slow_job](const password_job&)
			                       {
				                       std::this_thread::sleep_for(slow_job);
				                       password_outcome outcome;
				                       outcome.ok = true;
				                       return outcome;
			                       },
			                       per_address);
			worker.start();
			const bool flood_first = worker.submit(1, password_job{}, address);
			const bool flood_second = worker.submit(2, password_job{}, address);
			const bool flood_third = worker.submit(3, password_job{}, address);
			check(flood_first && flood_second && !flood_third,
			      "password worker: past the per-address limit that address's next job is refused");
			check(worker.submit(4, password_job{}, other_address),
			      "password worker: another address is accepted while the first sits at its limit");
			const std::vector<password_outcome> drained = wait_for_outcomes(worker, per_address + 1);
			check(drained.size() == per_address + 1 && worker.pending_count() == 0,
			      "password worker: the per-address jobs finish");
			check(worker.submit(5, password_job{}, address),
			      "password worker: the address is accepted again once its jobs finished");
			worker.stop();
		}
		return check.ok();
	}
#endif

} // namespace hb::server::login
