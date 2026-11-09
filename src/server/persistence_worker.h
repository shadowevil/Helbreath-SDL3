#pragma once

#include "persistence_backend.h"
#include "persistence_unit.h"

#include "shared/db/database.h"
#include "shared/util/claude_testing.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <variant>
#include <vector>

namespace hb::server
{

	// The world's two database threads (db_off_tick sect. 7 "Cache recheck"): the ordered writer, and a reader for
	// reads that need no place in the write order. Each names its log lines and its connection.
	inline constexpr std::string_view persistence_writer_name = "persistence";
	inline constexpr std::string_view persistence_reader_name = "cache reader";

	// Where the flush linger is measured from (db_off_tick sect. 7 "Loss window").
	enum class linger_anchor
	{
		// From the worker's wake-up, restarted before every batch: a unit queued during a commit waits the
		// commit plus a whole fresh linger.
		worker_wake,
		// From the oldest queued unit's enqueue: a batch starts no later than a linger after its oldest unit was
		// queued, or once the commit ahead of it ends.
		oldest_unit,
	};

	// Each anchor's name in the config and the log.
	inline constexpr std::string_view linger_anchor_worker_wake_name = "worker_wake";
	inline constexpr std::string_view linger_anchor_oldest_unit_name = "oldest_unit";

	[[nodiscard]] std::string_view linger_anchor_name(linger_anchor anchor);
	[[nodiscard]] std::optional<linger_anchor> linger_anchor_from_name(std::string_view name);

	// The worker's tunables (db_off_tick sect. 4.2-4.4). Named for what they bound.
	struct persistence_settings
	{
		// The worker's name in its log lines.
		std::string name{persistence_writer_name};
		// How long the worker gathers before it commits (sect. 4.2), measured from the oldest queued unit - the
		// user's loss-window default, 2026-09-29 (sect. 7).
		std::chrono::milliseconds flush_linger{20};
		linger_anchor anchor = linger_anchor::oldest_unit;
		// Statements per transaction; an atomic unit larger than this still lands whole.
		std::size_t max_ops_per_transaction = 100;
		// The wait before a batch that lost its connection is retried - the facade's own reopen spacing.
		std::chrono::milliseconds connection_retry{5000};
		// The wait before a deadlocked or lock-timed-out batch is retried.
		std::chrono::milliseconds retryable_retry{50};
		// Past either soft limit the world refuses NEW logins (sect. 4.3); the queue still never drops a write.
		std::chrono::milliseconds soft_limit_age{5000};
		std::size_t soft_limit_ops = 50000;
		// How often a non-empty queue is reported (sect. 4.3).
		std::chrono::seconds metrics_period{60};
		// The whole shutdown drain's bound (sect. 4.8).
		std::chrono::seconds drain_bound{60};
	};

	// What the queue looks like, as of the tick's last pump.
	struct persistence_stats
	{
		// Enqueued and not yet landed or dropped (the tick's own unhanded list included).
		std::size_t pending_ops = 0;
		std::size_t pending_items = 0;
		// The oldest pending item's age, 0 when none.
		double oldest_pending_seconds = 0.0;
		// The last attempt to reach MySQL failed on the connection; cleared by the next commit.
		bool unreachable = false;
		// HB-0845: how long `unreachable` has held without a break, as of the last pump; 0 when reachable.
		double unreachable_seconds = 0.0;
		std::uint64_t committed_ops = 0;
		std::uint64_t dropped_ops = 0;
		std::uint64_t transactions = 0;
		std::uint64_t read_jobs = 0;
	};

	// THE WORLD SERVER'S PERSISTENCE WORKER (.claude/design/plans/completed/db_off_tick.md sect. 4): one thread, one
	// connection, one FIFO queue in total order; the tick never waits, and a failed batch is retried whole (4.4).
	class persistence_worker
	{
	public:
		persistence_worker(std::unique_ptr<persistence_backend> backend, const persistence_settings& settings);
		~persistence_worker();

		persistence_worker(const persistence_worker&) = delete;
		persistence_worker& operator=(const persistence_worker&) = delete;

		// Starts the thread and waits for its backend to open. False after logging.
		[[nodiscard]] bool start();

		// --- tick thread only ---
		// Appended to the tick's own list; handed over at the next pump. No lock.
		void enqueue(write_unit unit);
		void enqueue(read_job job);
		// Once per loop pass: hands the tick's list to the worker (one lock), then applies every completion
		// that came back and logs the queue on its period.
		void pump();
		[[nodiscard]] const persistence_stats& stats() const
		{
			return m_stats;
		}
		// MySQL answered the last attempt and the queue is under both soft limits (sect. 4.3, user Q3).
		[[nodiscard]] bool admits_new_logins() const;
		// HB-0887: what a refused unit's ledger postings are handed to on the tick, ahead of its on_refused. Set and
		// read on the tick only (pump applies completions), so it is set before the first pump.
		void set_ledger_refusal(ledger_refusal hook)
		{
			m_ledger_refusal = std::move(hook);
		}
		// Hands over what is left, lets the worker drain it under drain_bound, joins, and applies the last
		// completions. What cannot land (MySQL unreachable) is logged and dropped. Idempotent.
		void stop_and_drain();

#ifdef DEF_CLAUDE_TESTING
		// Ordering, batching, splitting, replay, refusal and drain, driven through a scripted backend.
		[[nodiscard]] static bool self_test_queue();
		// The units enqueued on the tick and not yet handed to the worker, for a world self-test to read (HB-0597).
		[[nodiscard]] std::vector<write_unit> self_test_outgoing_units() const
		{
			std::vector<write_unit> units;
			for (const queued_item& item : m_outgoing)
			{
				if (const write_unit* unit = std::get_if<write_unit>(&item.body))
				{
					units.push_back(*unit);
				}
			}
			return units;
		}
		// HB-0890: the read jobs with this label enqueued and not yet handed to the worker, in queue order.
		[[nodiscard]] std::vector<read_job> self_test_outgoing_reads(std::string_view label) const
		{
			std::vector<read_job> jobs;
			for (const queued_item& item : m_outgoing)
			{
				const read_job* job = std::get_if<read_job>(&item.body);
				if (job != nullptr && job->label == label)
				{
					jobs.push_back(*job);
				}
			}
			return jobs;
		}
#endif

	private:
		// A slice of the head of the worker's list that goes into one transaction.
		struct batch_segment
		{
			std::size_t item = 0;
			std::size_t first_op = 0;
			std::size_t op_count = 0;
		};

		// How one transaction attempt ended.
		enum class attempt_result
		{
			committed,
			// An atomic unit was refused and dropped; the rest is retried at once.
			retry_now,
			// The connection or a lock failed it; the same batch is retried after a wait.
			retry_later,
		};

		// What the worker last published for the tick: its own list, its state and its totals.
		struct worker_report
		{
			std::size_t local_ops = 0;
			std::size_t local_items = 0;
			std::optional<std::chrono::steady_clock::time_point> local_oldest;
			bool unreachable = false;
			std::uint64_t committed_ops = 0;
			std::uint64_t dropped_ops = 0;
			std::uint64_t transactions = 0;
			std::uint64_t read_jobs = 0;
		};

		// A drain gives a connection failure this many attempts before it drops the rest (user Q3/Q4).
		static constexpr std::size_t drain_connection_attempts = 2;
		// A COMMIT slower than this is logged in every build, so a repeat of HB-0270's 9.6 s stall leaves evidence.
		static constexpr std::chrono::milliseconds slow_commit_threshold{1000};

		// When a linger that began now, over a queue whose oldest unit was enqueued at `oldest`, ends.
		[[nodiscard]] static std::chrono::steady_clock::time_point linger_end(
			const persistence_settings& settings, std::chrono::steady_clock::time_point now,
			std::chrono::steady_clock::time_point oldest);

		// --- worker thread ---
		void thread_main();
		// Waits for work (lingering after the first item), then moves the shared queue onto m_local.
		// False when stopping with nothing left.
		[[nodiscard]] bool take_work();
		// How many read jobs sit at the head of the shared queue; the caller holds m_mutex.
		[[nodiscard]] std::size_t leading_read_count_locked() const;
		// Moves the first `count` queued items onto m_local, keeping the tick's report whole; the caller holds m_mutex.
		void move_to_local_locked(std::size_t count);
		// Processes m_local until it is empty or a batch must wait; returns the wait (zero = none).
		[[nodiscard]] std::chrono::milliseconds process_local();
		void run_read_job(read_job& job);
		[[nodiscard]] std::vector<batch_segment> plan_batch() const;
		[[nodiscard]] attempt_result attempt_batch(const std::vector<batch_segment>& batch);
		// Executes one segment inside the open transaction: each run of one bulk shape as a multi-row write, the
		// rest - and a run the database refused whole - a statement at a time. A value ends the attempt.
		[[nodiscard]] std::optional<attempt_result> execute_segment(const batch_segment& segment);
		// One statement of the unit at `item`; a refusal costs that statement, or its whole atomic unit.
		[[nodiscard]] std::optional<attempt_result> execute_statement(std::size_t item, const write_op& op);
		// Drops the atomic unit a refused statement belongs to, rolled back whole.
		void drop_refused_unit(std::size_t item, const hb::shared::db::failure& failure);
		// Consumes the committed segments from the head of m_local.
		void retire_batch(const std::vector<batch_segment>& batch);
		// The wait before a failed batch is retried; during a drain, dropping everything instead.
		[[nodiscard]] std::chrono::milliseconds on_transient_failure(hb::shared::db::failure_kind kind);
		// Logs every item left, by label, and removes it (shutdown with MySQL unreachable, or the drain bound).
		void drop_local(std::string_view reason);
		// Refreshes the report under the lock and posts completions.
		void publish(std::vector<persistence_completion> completions);
		[[nodiscard]] static bool is_transient(hb::shared::db::failure_kind kind);
		[[nodiscard]] static std::string describe(const write_op& op);

		// --- tick thread ---
		// Moves the tick's list onto the shared queue; the caller holds m_mutex.
		void hand_over_locked(std::chrono::steady_clock::time_point now);
		void log_admission_and_metrics(std::chrono::steady_clock::time_point now);

		std::unique_ptr<persistence_backend> m_backend;
		persistence_settings m_settings;
		std::thread m_thread;
		// HB-0887: set once on the tick before the first unit; run on the tick for a refused unit's ledger postings.
		ledger_refusal m_ledger_refusal;

		// --- shared, under m_mutex (m_stopping is also read bare by the worker between batches) ---
		std::mutex m_mutex;
		std::condition_variable m_wake;
		std::deque<queued_item> m_queue;
		std::size_t m_queued_ops = 0;
		std::vector<persistence_completion> m_completions;
		worker_report m_report;
		std::atomic<bool> m_stopping = false;
		std::chrono::steady_clock::time_point m_drain_deadline{};
		bool m_started = false;
		bool m_open_failed = false;

		// --- worker thread only ---
		std::deque<queued_item> m_local;
		// Statements of the head unit already landed (a non-atomic unit split across transactions).
		std::size_t m_head_offset = 0;
		// The head batch may already have landed (its COMMIT went unanswered): inserts check before writing.
		bool m_replay = false;
		bool m_unreachable = false;
		// Refused statements of the batch in flight, counted as dropped only once that batch commits.
		std::size_t m_refused_in_batch = 0;
		hb::shared::db::failure_kind m_failed_kind = hb::shared::db::failure_kind::none;
		std::size_t m_drain_failures = 0;
		// The retry wait was chosen during the drain, so a stop must not cut it short (it is the drain's own).
		bool m_wait_is_drain_retry = false;
		std::uint64_t m_committed_ops = 0;
		std::uint64_t m_dropped_ops = 0;
		std::uint64_t m_transactions = 0;
		std::uint64_t m_read_jobs = 0;
#ifdef DEF_CLAUDE_TESTING
		// Batch timing for the per-transaction debug line (the crash window measurement).
		std::chrono::steady_clock::time_point m_batch_began{};
		std::chrono::steady_clock::time_point m_commit_began{};
#endif

		// --- tick thread only ---
		std::vector<queued_item> m_outgoing;
		persistence_stats m_stats;
		std::optional<std::chrono::steady_clock::time_point> m_unreachable_since; // HB-0845
		bool m_was_admitting = true;
		bool m_drained = false;
		std::chrono::steady_clock::time_point m_last_metrics{};
	};

} // namespace hb::server
