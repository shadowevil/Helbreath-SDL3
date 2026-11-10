#include "persistence_worker.h"

#include "shared/util/log.h"
#include "shared/util/self_test.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <initializer_list>
#include <map>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <variant>

namespace hb::server
{

	std::string_view linger_anchor_name(linger_anchor anchor)
	{
		return anchor == linger_anchor::oldest_unit ? linger_anchor_oldest_unit_name : linger_anchor_worker_wake_name;
	}

	std::optional<linger_anchor> linger_anchor_from_name(std::string_view name)
	{
		if (name == linger_anchor_worker_wake_name)
		{
			return linger_anchor::worker_wake;
		}
		if (name == linger_anchor_oldest_unit_name)
		{
			return linger_anchor::oldest_unit;
		}
		return std::nullopt;
	}

	std::size_t op_count(const queued_item& item)
	{
		if (const write_unit* unit = std::get_if<write_unit>(&item.body))
		{
			return unit->ops.size();
		}
		return 0;
	}

	write_op shaped_row(write_kind kind, const row_shape& shape, hb::shared::db::value_row row)
	{
		if (kind != write_kind::insert && kind != write_kind::overwrite)
		{
			throw std::invalid_argument("shaped_row: only an insert or an overwrite has a shape");
		}
		if (row.size() != shape.columns.size())
		{
			throw std::invalid_argument("shaped_row: a row of " + shape.table + " has the wrong value count");
		}
		write_op op;
		op.kind = kind;
		op.schema = shape.schema;
		op.shape = &shape;
		op.row = std::move(row);
		return op;
	}

	write_op unshaped(const write_op& op)
	{
		if (op.shape == nullptr)
		{
			return op;
		}
		write_op named;
		named.kind = op.kind;
		named.schema = op.shape->schema;
		named.table = op.shape->table;
		for (std::size_t column = 0; column < op.shape->columns.size(); ++column)
		{
			named.values.emplace(op.shape->columns[column], op.row[column]);
		}
		for (const std::string& key : op.shape->key_columns)
		{
			named.condition.emplace(key, named.values.at(key));
		}
		return named;
	}

	std::int64_t execute_conditioned(hb::shared::db::database& view, const write_op& op)
	{
		if (op.kind != write_kind::update)
		{
			return view.remove(op.table, op.condition);
		}
		if (!op.excluded.has_value())
		{
			return view.update(op.table, op.values, op.condition);
		}
		const std::int64_t matched = view.update(op.table, op.values, op.condition, *op.excluded);
		if (matched > 0)
		{
			log::info("persistence: {}.{} - {} row(s) whose {} is outside the {} kept value(s) updated",
			          hb::shared::db::database_key(op.schema), op.table, matched, op.excluded->column,
			          op.excluded->values.size());
		}
		return matched;
	}

	std::size_t bulk_run_length(std::span<const write_op> ops)
	{
		if (ops.empty())
		{
			return 0;
		}
		const write_op& first = ops.front();
		std::size_t length = 1;
		if (first.shape == nullptr)
		{
			return length;
		}
		while (length < ops.size() && ops[length].shape == first.shape && ops[length].kind == first.kind)
		{
			++length;
		}
		return length;
	}

	write_unit single_statement_unit(std::string_view label, write_op op)
	{
		write_unit unit;
		unit.label = std::string(label);
		unit.ops.push_back(std::move(op));
		return unit;
	}

	persistence_worker::persistence_worker(std::unique_ptr<persistence_backend> backend,
	                                       const persistence_settings& settings)
		: m_backend(std::move(backend)), m_settings(settings)
	{
	}

	persistence_worker::~persistence_worker()
	{
		stop_and_drain();
	}

	bool persistence_worker::start()
	{
		m_thread = std::thread(&persistence_worker::thread_main, this);
		bool opened = false;
		{
			std::unique_lock lock(m_mutex);
			m_wake.wait(lock, [this] { return m_started || m_open_failed; });
			opened = m_started;
		}
		if (!opened)
		{
			m_thread.join();
			m_drained = true;
			log::error("{}: the worker's database connection did not open - the world cannot save", m_settings.name);
			return false;
		}
		m_last_metrics = std::chrono::steady_clock::now();
		log::debug("{}: worker started (linger {} ms, anchor {}, up to {} statement(s) per transaction)",
		           m_settings.name, m_settings.flush_linger.count(), linger_anchor_name(m_settings.anchor),
		           m_settings.max_ops_per_transaction);
		return true;
	}

	// --- tick thread ---

	void persistence_worker::enqueue(write_unit unit)
	{
		m_outgoing.push_back(queued_item{std::move(unit), std::chrono::steady_clock::now()});
	}

	void persistence_worker::enqueue(read_job job)
	{
		m_outgoing.push_back(queued_item{std::move(job), std::chrono::steady_clock::now()});
	}

	void persistence_worker::hand_over_locked(std::chrono::steady_clock::time_point now)
	{
		for (queued_item& item : m_outgoing)
		{
			m_queued_ops += op_count(item);
			m_queue.push_back(std::move(item));
		}
		m_outgoing.clear();

		// The tick's view of the queue: what it handed over plus what the worker last said it holds.
		std::optional<std::chrono::steady_clock::time_point> oldest = m_report.local_oldest;
		if (!m_queue.empty() && (!oldest.has_value() || m_queue.front().enqueued_at < *oldest))
		{
			oldest = m_queue.front().enqueued_at;
		}
		m_stats.pending_ops = m_queued_ops + m_report.local_ops;
		m_stats.pending_items = m_queue.size() + m_report.local_items;
		m_stats.oldest_pending_seconds =
			oldest.has_value() ? std::chrono::duration<double>(now - *oldest).count() : 0.0;
		m_stats.unreachable = m_report.unreachable;
		if (!m_stats.unreachable)
		{
			m_unreachable_since.reset();
		}
		else if (!m_unreachable_since.has_value())
		{
			m_unreachable_since = now;
		}
		m_stats.unreachable_seconds =
			m_unreachable_since.has_value() ? std::chrono::duration<double>(now - *m_unreachable_since).count() : 0.0;
		m_stats.committed_ops = m_report.committed_ops;
		m_stats.dropped_ops = m_report.dropped_ops;
		m_stats.transactions = m_report.transactions;
		m_stats.read_jobs = m_report.read_jobs;
	}

	void persistence_worker::pump()
	{
		const auto now = std::chrono::steady_clock::now();
		const bool handing = !m_outgoing.empty();
		std::vector<persistence_completion> completions;
		{
			const std::scoped_lock lock(m_mutex);
			hand_over_locked(now);
			completions.swap(m_completions);
		}
		if (handing)
		{
			m_wake.notify_all();
		}
		for (persistence_completion& completion : completions)
		{
			completion();
		}
		log_admission_and_metrics(now);
	}

	bool persistence_worker::admits_new_logins() const
	{
		return !m_stats.unreachable &&
		       m_stats.oldest_pending_seconds <
		           std::chrono::duration<double>(m_settings.soft_limit_age).count() &&
		       m_stats.pending_ops < m_settings.soft_limit_ops;
	}

	void persistence_worker::log_admission_and_metrics(std::chrono::steady_clock::time_point now)
	{
		const bool admitting = admits_new_logins();
		if (admitting != m_was_admitting)
		{
			m_was_admitting = admitting;
			if (admitting)
			{
				log::info("persistence: new logins admitted again ({} statement(s) pending)", m_stats.pending_ops);
			}
			else
			{
				log::warning("persistence: new logins refused - {}; {} statement(s) in {} item(s) held in memory, the "
				             "oldest {:.1f} s old",
				             m_stats.unreachable ? "MySQL is unreachable" : "the save queue is past its soft limit",
				             m_stats.pending_ops, m_stats.pending_items, m_stats.oldest_pending_seconds);
			}
		}
		if (now - m_last_metrics < m_settings.metrics_period)
		{
			return;
		}
		m_last_metrics = now;
		if (m_stats.pending_ops == 0)
		{
			return;
		}
		log::info("persistence: {} statement(s) in {} item(s) pending, the oldest {:.1f} s old; {} committed in {} "
		          "transaction(s), {} dropped, {} read job(s) so far",
		          m_stats.pending_ops, m_stats.pending_items, m_stats.oldest_pending_seconds, m_stats.committed_ops,
		          m_stats.transactions, m_stats.dropped_ops, m_stats.read_jobs);
	}

	void persistence_worker::stop_and_drain()
	{
		if (m_drained)
		{
			return;
		}
		m_drained = true;
		if (!m_thread.joinable())
		{
			const std::size_t never_ran = m_outgoing.size() + m_queue.size();
			if (never_ran != 0)
			{
				log::error("{}: {} item(s) were queued for a worker that never ran - dropped unsaved",
				           m_settings.name, never_ran);
			}
			return;
		}
		const auto started = std::chrono::steady_clock::now();
		{
			const std::scoped_lock lock(m_mutex);
			hand_over_locked(started);
			m_drain_deadline = started + m_settings.drain_bound;
			m_stopping = true;
		}
		m_wake.notify_all();
		log::info("{}: draining {} statement(s) in {} item(s) before shutdown", m_settings.name,
		          m_stats.pending_ops, m_stats.pending_items);
		m_thread.join();

		std::vector<persistence_completion> completions;
		{
			const std::scoped_lock lock(m_mutex);
			completions.swap(m_completions);
			hand_over_locked(std::chrono::steady_clock::now());
		}
		for (persistence_completion& completion : completions)
		{
			completion();
		}
		const double drain_ms =
			std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
		log::info("{}: worker stopped after a {:.0f} ms drain - {} statement(s) committed in {} "
		          "transaction(s), {} dropped, {} read job(s) over its life",
		          m_settings.name, drain_ms, m_stats.committed_ops, m_stats.transactions, m_stats.dropped_ops,
		          m_stats.read_jobs);
	}

	// --- worker thread ---

	void persistence_worker::thread_main()
	{
		if (!m_backend->open())
		{
			{
				const std::scoped_lock lock(m_mutex);
				m_open_failed = true;
			}
			m_wake.notify_all();
			return;
		}
		{
			const std::scoped_lock lock(m_mutex);
			m_started = true;
		}
		m_wake.notify_all();

		while (take_work())
		{
			const std::chrono::milliseconds wait = process_local();
			if (wait.count() <= 0)
			{
				continue;
			}
			// A stop cuts a running-time wait short: the drain gets its own attempt at once.
			std::unique_lock lock(m_mutex);
			m_wake.wait_for(lock, wait, [this] { return m_stopping && !m_wait_is_drain_retry; });
		}
		m_backend->close();
	}

	bool persistence_worker::take_work()
	{
		std::unique_lock lock(m_mutex);
		if (m_local.empty())
		{
			m_wake.wait(lock, [this] { return !m_queue.empty() || m_stopping; });
			if (m_queue.empty())
			{
				return false;
			}
			// A read at the head has no writes ahead of it to gather with, so it runs now: only the leading
			// reads move, and whatever queued behind them keeps its own linger for the next call.
			if (std::holds_alternative<read_job>(m_queue.front().body))
			{
				move_to_local_locked(leading_read_count_locked());
				return true;
			}
			// Linger: gather more of the tick's work into this transaction, unless it is already full. The queue
			// front is the oldest unit pending: the worker's own list is empty here.
			const auto until = linger_end(m_settings, std::chrono::steady_clock::now(), m_queue.front().enqueued_at);
			m_wake.wait_until(lock, until,
			                  [this] { return m_queued_ops >= m_settings.max_ops_per_transaction || m_stopping; });
		}
		move_to_local_locked(m_queue.size());
		return true;
	}

	std::size_t persistence_worker::leading_read_count_locked() const
	{
		std::size_t count = 0;
		while (count < m_queue.size() && std::holds_alternative<read_job>(m_queue[count].body))
		{
			++count;
		}
		return count;
	}

	void persistence_worker::move_to_local_locked(std::size_t count)
	{
		// What moves to the worker's list stays counted for the tick until the next publish says otherwise.
		if (!m_report.local_oldest.has_value() && count != 0)
		{
			m_report.local_oldest = m_queue.front().enqueued_at;
		}
		for (std::size_t moved = 0; moved < count; ++moved)
		{
			const std::size_t ops = op_count(m_queue.front());
			m_report.local_ops += ops;
			m_queued_ops -= ops;
			m_local.push_back(std::move(m_queue.front()));
			m_queue.pop_front();
		}
		m_report.local_items += count;
	}

	std::chrono::steady_clock::time_point persistence_worker::linger_end(const persistence_settings& settings,
	                                                                  std::chrono::steady_clock::time_point now,
	                                                                  std::chrono::steady_clock::time_point oldest)
	{
		if (settings.anchor == linger_anchor::oldest_unit)
		{
			return oldest + settings.flush_linger; // may be past already: the batch starts at once
		}
		return now + settings.flush_linger;
	}

	std::chrono::milliseconds persistence_worker::process_local()
	{
		while (!m_local.empty())
		{
			if (m_stopping && std::chrono::steady_clock::now() >= m_drain_deadline)
			{
				drop_local("the shutdown drain passed its bound");
				break;
			}
			if (read_job* job = std::get_if<read_job>(&m_local.front().body))
			{
				run_read_job(*job);
				continue;
			}
			const std::vector<batch_segment> batch = plan_batch();
			const attempt_result result = attempt_batch(batch);
			if (result == attempt_result::committed)
			{
				retire_batch(batch);
				continue;
			}
			if (result == attempt_result::retry_later)
			{
				const std::chrono::milliseconds wait = on_transient_failure(m_failed_kind);
				if (wait.count() > 0)
				{
					return wait;
				}
			}
		}
		return std::chrono::milliseconds{0};
	}

	void persistence_worker::run_read_job(read_job& job)
	{
		persistence_completion completion;
		try
		{
			completion = m_backend->run_read(job.work);
		}
		catch (const std::exception& failure)
		{
			log::error("{}: read job '{}' failed: {}", m_settings.name, job.label, failure.what());
		}
		m_local.pop_front();
		++m_read_jobs;
		std::vector<persistence_completion> completions;
		if (completion)
		{
			completions.push_back(std::move(completion));
		}
		publish(std::move(completions));
	}

	std::vector<persistence_worker::batch_segment> persistence_worker::plan_batch() const
	{
		std::vector<batch_segment> batch;
		std::size_t ops = 0;
		const std::size_t budget = m_settings.max_ops_per_transaction;
		for (std::size_t index = 0; index < m_local.size() && ops < budget; ++index)
		{
			const write_unit* unit = std::get_if<write_unit>(&m_local[index].body);
			if (unit == nullptr)
			{
				break; // a read job ends the batch: it must see the writes before it
			}
			const std::size_t first = (index == 0) ? m_head_offset : 0;
			const std::size_t remaining = unit->ops.size() - first;
			if (unit->atomic)
			{
				// Whole or not at all; an atomic unit alone may exceed the budget.
				if (!batch.empty() && ops + remaining > budget)
				{
					break;
				}
				batch.push_back({index, first, remaining});
				ops += remaining;
				continue;
			}
			const std::size_t take = std::min(budget - ops, remaining);
			batch.push_back({index, first, take});
			ops += take;
		}
		return batch;
	}

	bool persistence_worker::is_transient(hb::shared::db::failure_kind kind)
	{
		return kind == hb::shared::db::failure_kind::connection_lost ||
		       kind == hb::shared::db::failure_kind::commit_unknown ||
		       kind == hb::shared::db::failure_kind::retryable;
	}

	persistence_worker::attempt_result persistence_worker::attempt_batch(const std::vector<batch_segment>& batch)
	{
		m_failed_kind = hb::shared::db::failure_kind::none;
		m_refused_in_batch = 0;
#ifdef DEF_CLAUDE_TESTING
		m_batch_began = std::chrono::steady_clock::now();
#endif
		if (!m_backend->begin())
		{
			const hb::shared::db::failure_kind kind = m_backend->last_failure().kind;
			// A begin that failed for no stated reason is treated as the connection: retried, never dropped.
			m_failed_kind = is_transient(kind) ? kind : hb::shared::db::failure_kind::connection_lost;
			return attempt_result::retry_later;
		}
		for (const batch_segment& segment : batch)
		{
			const std::optional<attempt_result> ended = execute_segment(segment);
			if (ended.has_value())
			{
				return *ended;
			}
		}
#ifdef DEF_CLAUDE_TESTING
		m_commit_began = std::chrono::steady_clock::now();
#endif
		const auto commit_started = std::chrono::steady_clock::now();
		const bool committed = m_backend->commit();
		const auto commit_took =
			std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - commit_started);
		if (commit_took >= slow_commit_threshold)
		{
			log::warning("persistence: COMMIT took {} ms ({}; check MySQL disk flush or contention)", commit_took.count(),
			             committed ? "committed" : "failed");
		}
		if (!committed)
		{
			const hb::shared::db::failure_kind kind = m_backend->last_failure().kind;
			m_backend->rollback();
			m_failed_kind = is_transient(kind) ? kind : hb::shared::db::failure_kind::commit_unknown;
			return attempt_result::retry_later;
		}
		return attempt_result::committed;
	}

	std::optional<persistence_worker::attempt_result> persistence_worker::execute_segment(const batch_segment& segment)
	{
		const write_unit& unit = std::get<write_unit>(m_local[segment.item].body);
		const std::span<const write_op> ops(unit.ops.data() + segment.first_op, segment.op_count);
		std::size_t next = 0;
		while (next < ops.size())
		{
			const std::size_t run = bulk_run_length(ops.subspan(next));
			if (run >= min_bulk_run)
			{
				if (m_backend->execute_run(ops.subspan(next, run), m_replay))
				{
					next += run;
					continue;
				}
				const hb::shared::db::failure failure = m_backend->last_failure();
				if (is_transient(failure.kind))
				{
					m_backend->rollback();
					m_failed_kind = failure.kind;
					return attempt_result::retry_later;
				}
				// Undone whole and the transaction stands: one at a time, only the refused statement is lost.
				log::warning("persistence: '{}' multi-row write of {} statement(s) refused ({} {}): {} - running them "
				             "one at a time",
				             unit.label, run, hb::shared::db::failure_kind_name(failure.kind), failure.native_code,
				             failure.message);
			}
			for (const std::size_t run_end = next + run; next < run_end; ++next)
			{
				const std::optional<attempt_result> ended = execute_statement(segment.item, ops[next]);
				if (ended.has_value())
				{
					return ended;
				}
			}
		}
		return std::nullopt;
	}

	std::optional<persistence_worker::attempt_result> persistence_worker::execute_statement(std::size_t item,
	                                                                                         const write_op& op)
	{
		if (m_backend->execute(op, m_replay))
		{
			return std::nullopt;
		}
		const hb::shared::db::failure failure = m_backend->last_failure();
		if (is_transient(failure.kind))
		{
			m_backend->rollback();
			m_failed_kind = failure.kind;
			return attempt_result::retry_later;
		}
		const write_unit& unit = std::get<write_unit>(m_local[item].body);
		if (unit.atomic)
		{
			m_backend->rollback();
			drop_refused_unit(item, failure);
			return attempt_result::retry_now;
		}
		// MySQL undid only this statement; the rest of the transaction stands (sect. 4.4).
		log::error("persistence: '{}' statement refused ({} {}): {} - dropped: {}", unit.label,
		           hb::shared::db::failure_kind_name(failure.kind), failure.native_code, failure.message, describe(op));
		++m_refused_in_batch;
		return std::nullopt;
	}

	void persistence_worker::drop_refused_unit(std::size_t item, const hb::shared::db::failure& failure)
	{
		write_unit& unit = std::get<write_unit>(m_local[item].body);
		std::string statements;
		for (const write_op& op : unit.ops)
		{
			statements += std::format("{}{}", statements.empty() ? "" : "; ", describe(op));
		}
		log::error("persistence: atomic '{}' refused ({} {}): {} - the whole unit is dropped: {}", unit.label,
		           hb::shared::db::failure_kind_name(failure.kind), failure.native_code, failure.message, statements);
		m_dropped_ops += unit.ops.size();
		std::vector<persistence_completion> completions;
		if (!unit.ledger.empty())
		{
			// HB-0887: the mirror forgets the postings first, so the undo below sees the balances the database holds.
			// The hook is read on the tick that applies this, never on the worker thread.
			completions.push_back(
				[this, postings = std::move(unit.ledger)]()
				{
					if (m_ledger_refusal)
					{
						m_ledger_refusal(postings);
					}
				});
		}
		if (unit.on_refused)
		{
			completions.push_back(std::move(unit.on_refused));
		}
		m_local.erase(m_local.begin() + static_cast<std::ptrdiff_t>(item));
		publish(std::move(completions));
	}

	void persistence_worker::retire_batch(const std::vector<batch_segment>& batch)
	{
		std::size_t landed = 0;
		for (const batch_segment& segment : batch)
		{
			landed += segment.op_count;
		}
		m_committed_ops += landed - m_refused_in_batch;
		m_dropped_ops += m_refused_in_batch;
		++m_transactions;
		m_replay = false;
		m_drain_failures = 0;
		if (m_unreachable)
		{
			m_unreachable = false;
			log::warning("persistence: MySQL answered again - the held statements are landing in order");
		}

		const batch_segment& last = batch.back();
		const std::size_t last_size = std::get<write_unit>(m_local[last.item].body).ops.size();
		const bool last_complete = last.first_op + last.op_count >= last_size;
		const std::size_t complete_items = last.item + (last_complete ? 1 : 0);
		const auto now = std::chrono::steady_clock::now();
#ifdef DEF_CLAUDE_TESTING
		// Queued -> committed is the window a crash can lose: the reply went out when the unit was queued.
		using milliseconds_double = std::chrono::duration<double, std::milli>;
		log::debug("persistence: batch {} statement(s) in {} unit(s) - executed {:.2f} ms, committed {:.2f} ms; "
		           "queued -> committed {:.1f} ms oldest, {:.1f} ms newest",
		           landed, batch.size(), milliseconds_double(m_commit_began - m_batch_began).count(),
		           milliseconds_double(now - m_commit_began).count(),
		           milliseconds_double(now - m_local[batch.front().item].enqueued_at).count(),
		           milliseconds_double(now - m_local[last.item].enqueued_at).count());
#endif
		for (std::size_t done = 0; done < complete_items; ++done)
		{
			const queued_item& item = m_local.front();
			const write_unit& unit = std::get<write_unit>(item.body);
			if (unit.report)
			{
				log::info("persistence: '{}' landed - {} statement(s), {:.0f} ms after it was queued", unit.label,
				          unit.ops.size(), std::chrono::duration<double, std::milli>(now - item.enqueued_at).count());
			}
			m_local.pop_front();
		}
		m_head_offset = last_complete ? 0 : last.first_op + last.op_count;
		publish({});
	}

	std::chrono::milliseconds persistence_worker::on_transient_failure(hb::shared::db::failure_kind kind)
	{
		const bool connection_failure = kind != hb::shared::db::failure_kind::retryable;
		if (kind == hb::shared::db::failure_kind::commit_unknown)
		{
			m_replay = true; // sticky until this batch commits: the first COMMIT may have landed
		}
		if (connection_failure && !m_unreachable)
		{
			m_unreachable = true;
			log::warning("persistence: MySQL did not take a batch ({}) - the world keeps running in memory and "
			             "retries in order every {} ms",
			             hb::shared::db::failure_kind_name(kind), m_settings.connection_retry.count());
		}
		publish({});
		m_wait_is_drain_retry = m_stopping;
		if (!m_wait_is_drain_retry)
		{
			return connection_failure ? m_settings.connection_retry : m_settings.retryable_retry;
		}
		++m_drain_failures;
		if (connection_failure && m_drain_failures >= drain_connection_attempts)
		{
			drop_local("MySQL is unreachable at shutdown");
			return std::chrono::milliseconds{0};
		}
		return connection_failure ? std::chrono::milliseconds{0} : m_settings.retryable_retry;
	}

	void persistence_worker::drop_local(std::string_view reason)
	{
		std::map<std::string, std::size_t> ops_by_label;
		std::size_t dropped = 0;
		std::size_t read_jobs = 0;
		bool head = true;
		for (const queued_item& item : m_local)
		{
			if (const write_unit* unit = std::get_if<write_unit>(&item.body))
			{
				const std::size_t ops = unit->ops.size() - (head ? m_head_offset : 0);
				ops_by_label[unit->label] += ops;
				dropped += ops;
				// HB-0845: each unit lost, with whose rows it held, so the rollback can be explained to a player
				std::string characters;
				for (const std::int64_t character : unit->characters)
				{
					characters += std::format("{}{}", characters.empty() ? "" : ", ", character);
				}
				log::error("persistence: dropped unsaved '{}' ({} statement(s)) for character(s) {}", unit->label, ops,
				           characters.empty() ? "none named" : characters);
			}
			else
			{
				++read_jobs;
			}
			head = false;
		}
		std::string labels;
		for (const auto& [label, ops] : ops_by_label)
		{
			labels += std::format("{}{} x{}", labels.empty() ? "" : ", ", label, ops);
		}
		log::error("persistence: {} - {} statement(s) dropped unsaved ({}), {} read job(s) abandoned", reason,
		           dropped, labels.empty() ? "none" : labels, read_jobs);
		m_dropped_ops += dropped;
		m_local.clear();
		m_head_offset = 0;
		m_replay = false;
		publish({});
	}

	void persistence_worker::publish(std::vector<persistence_completion> completions)
	{
		std::size_t local_ops = 0;
		bool head = true;
		for (const queued_item& item : m_local)
		{
			local_ops += op_count(item) - (head ? m_head_offset : 0);
			head = false;
		}
		const std::scoped_lock lock(m_mutex);
		m_report.local_ops = local_ops;
		m_report.local_items = m_local.size();
		m_report.local_oldest = m_local.empty()
		                            ? std::nullopt
		                            : std::optional<std::chrono::steady_clock::time_point>(m_local.front().enqueued_at);
		m_report.unreachable = m_unreachable;
		m_report.committed_ops = m_committed_ops;
		m_report.dropped_ops = m_dropped_ops;
		m_report.transactions = m_transactions;
		m_report.read_jobs = m_read_jobs;
		for (persistence_completion& completion : completions)
		{
			m_completions.push_back(std::move(completion));
		}
	}

	std::string persistence_worker::describe(const write_op& statement)
	{
		const write_op op = unshaped(statement);
		// HB-0562: logistics rows are what players said and to whom; the log outlives the table, so no text goes in
		const bool redact_text = op.schema == hb::shared::db::schema_kind::logistics;
		constexpr std::string_view redacted_text = "<redacted>";
		const auto render = [redact_text, redacted_text](const hb::shared::db::value& cell) -> std::string
		{
			if (const auto* number = std::get_if<std::int64_t>(&cell))
			{
				return std::to_string(*number);
			}
			if (const auto* real = std::get_if<double>(&cell))
			{
				return std::format("{}", *real);
			}
			if (const auto* text = std::get_if<std::string>(&cell))
			{
				return redact_text ? std::string(redacted_text) : std::format("'{}'", *text);
			}
			if (std::holds_alternative<std::nullptr_t>(cell))
			{
				return "NULL";
			}
			return "<blob>";
		};
		const auto render_map = [&render](const std::map<std::string, hb::shared::db::value>& cells)
		{
			std::string out;
			for (const auto& [name, cell] : cells)
			{
				out += std::format("{}{}={}", out.empty() ? "" : " ", name, render(cell));
			}
			return out;
		};
		const std::string_view verb = op.kind == write_kind::insert      ? "insert"
		                              : op.kind == write_kind::update    ? "update"
		                              : op.kind == write_kind::overwrite ? "overwrite"
		                                                                 : "remove";
		std::string excluded;
		if (op.excluded.has_value())
		{
			for (const hb::shared::db::value& kept : op.excluded->values)
			{
				excluded += std::format("{}{}", excluded.empty() ? "" : " ", render(kept));
			}
			excluded = std::format(" set and not in [{}] for {}", excluded, op.excluded->column);
		}
		return std::format("{} {}.{} [{}] where [{}]{}", verb, hb::shared::db::database_key(op.schema), op.table,
		                   render_map(op.values), render_map(op.condition), excluded);
	}

#ifdef DEF_CLAUDE_TESTING
	bool persistence_worker::self_test_queue()
	{
		using hb::shared::db::failure_kind;
		using call = scripted_persistence_backend::call;
		using script = std::vector<scripted_persistence_backend::scripted_failure>;
		hb::shared::util::self_test_checks check;

		persistence_settings fast;
		fast.flush_linger = std::chrono::milliseconds{1};
		fast.max_ops_per_transaction = 3;
		fast.connection_retry = std::chrono::milliseconds{10};
		fast.retryable_retry = std::chrono::milliseconds{1};

		// `count` inserts into table t keyed first, first + 1, ...
		const auto unit_of = [](std::string label, std::int64_t first, std::int64_t count, bool atomic)
		{
			write_unit unit;
			unit.label = std::move(label);
			unit.atomic = atomic;
			for (std::int64_t key = first; key < first + count; ++key)
			{
				unit.ops.push_back(write_op{write_kind::insert, hb::shared::db::schema_kind::gamedata, "t",
				                            {{"id", key}}, {{"id", key}}});
			}
			return unit;
		};
		// What the fake records for those keys, in order.
		const auto keys = [](std::initializer_list<int> ids)
		{
			std::vector<std::string> out;
			for (const int id : ids)
			{
				out.push_back(std::format("t:{}", id));
			}
			return out;
		};

		// Order, the statement budget, and a read job between writes.
		{
			auto backend = std::make_unique<scripted_persistence_backend>(script{});
			const scripted_persistence_backend& fake = *backend;
			persistence_worker worker(std::move(backend), fast);
			check(worker.start(), "persistence queue: the worker starts on its backend");
			std::size_t seen_by_read = 0;
			bool completion_ran = false;
			worker.enqueue(unit_of("a", 1, 5, false));
			// The test reads the fake's own log from the worker thread; a real job captures values only.
			worker.enqueue(read_job{"probe", [&fake, &seen_by_read, &completion_ran](hb::shared::db::connection&)
			                        {
				                        const std::size_t landed = fake.landed().size();
				                        return persistence_completion([landed, &seen_by_read, &completion_ran]
				                                                      {
					                                                      seen_by_read = landed;
					                                                      completion_ran = true;
				                                                      });
			                        }});
			worker.enqueue(unit_of("b", 6, 2, true));
			worker.enqueue(unit_of("c", 8, 1, false));
			worker.pump();
			worker.stop_and_drain();
			check(fake.landed() == keys({1, 2, 3, 4, 5, 6, 7, 8}),
			      "persistence queue: every statement lands once, in the order it was enqueued");
			check(completion_ran && seen_by_read == 5,
			      "persistence queue: a read job sees every write enqueued before it; its completion runs on the tick");
			check(fake.commits() == 3,
			      "persistence queue: a unit splits at the statement budget, a read job ends a batch, units share one");
			check(worker.stats().committed_ops == 8 && worker.stats().pending_ops == 0,
			      "persistence queue: the stats count every committed statement and nothing pending");
		}

		// A COMMIT whose reply was lost: the batch is replayed and nothing lands twice.
		{
			auto backend = std::make_unique<scripted_persistence_backend>(
				script{{call::commit, 1, failure_kind::commit_unknown, 0}});
			const scripted_persistence_backend& fake = *backend;
			persistence_worker worker(std::move(backend), fast);
			check(worker.start(), "persistence replay: the worker starts");
			worker.enqueue(unit_of("r", 1, 2, false));
			worker.pump();
			worker.stop_and_drain();
			check(fake.landed() == keys({1, 2}) && fake.replayed_executes() == 2 && fake.commits() == 1,
			      "persistence replay: an unanswered COMMIT is retried as a replay, and nothing lands twice");
		}

		// A refused statement in a plain unit costs only that statement.
		{
			auto backend = std::make_unique<scripted_persistence_backend>(
				script{{call::execute, 2, failure_kind::refused, 0}});
			const scripted_persistence_backend& fake = *backend;
			persistence_worker worker(std::move(backend), fast);
			check(worker.start(), "persistence refusal: the worker starts");
			worker.enqueue(unit_of("p", 1, 3, false));
			worker.pump();
			worker.stop_and_drain();
			check(fake.landed() == keys({1, 3}) && worker.stats().dropped_ops == 1 &&
			          worker.stats().committed_ops == 2,
			      "persistence refusal: a refused statement of a plain unit is dropped alone");
		}

		// A refused statement in an atomic unit drops that whole unit and nothing else.
		{
			persistence_settings roomy = fast;
			roomy.max_ops_per_transaction = 10;
			auto backend = std::make_unique<scripted_persistence_backend>(
				script{{call::execute, 3, failure_kind::refused, 0}});
			const scripted_persistence_backend& fake = *backend;
			persistence_worker worker(std::move(backend), roomy);
			check(worker.start(), "persistence atomic refusal: the worker starts");
			std::size_t told = 0;
			write_unit landing = unit_of("x", 1, 1, false);
			landing.on_refused = [&told] { told += 10; };
			write_unit refused = unit_of("y", 2, 2, true);
			refused.on_refused = [&told] { ++told; };
			worker.enqueue(std::move(landing));
			worker.enqueue(std::move(refused));
			worker.enqueue(unit_of("z", 4, 1, false));
			worker.pump();
			worker.stop_and_drain();
			check(fake.landed() == keys({1, 4}) && worker.stats().dropped_ops == 2 && fake.commits() == 1,
			      "persistence atomic refusal: the atomic unit is dropped whole, the batch around it lands");
			check(told == 1, "persistence atomic refusal: the dropped unit's owner is told once, on the tick; no other is");
		}

		// A guarded statement (must_match) meeting no row refuses its atomic unit whole (HB-0605).
		{
			auto backend = std::make_unique<scripted_persistence_backend>(script{});
			const scripted_persistence_backend& fake = *backend;
			persistence_worker worker(std::move(backend), fast);
			check(worker.start(), "persistence guarded write: the worker starts");
			const auto guarded = [](write_kind kind, std::int64_t key)
			{
				write_op op{kind, hb::shared::db::schema_kind::gamedata, "g", {}, {{"id", key}}};
				if (kind == write_kind::update)
				{
					op.values = {{"held", std::int64_t{2}}};
				}
				op.must_match = true;
				return op;
			};
			write_unit seed;
			seed.label = "seed";
			seed.ops.push_back(write_op{write_kind::insert, hb::shared::db::schema_kind::gamedata, "g",
			                            {{"id", std::int64_t{1}}, {"held", std::int64_t{1}}}, {{"id", std::int64_t{1}}}});
			std::size_t refused_told = 0;
			std::size_t landed_told = 0;
			write_unit stale;
			stale.label = "stale";
			stale.atomic = true;
			stale.ops.push_back(write_op{write_kind::insert, hb::shared::db::schema_kind::gamedata, "g",
			                             {{"id", std::int64_t{5}}, {"held", std::int64_t{5}}}, {{"id", std::int64_t{5}}}});
			stale.ops.push_back(guarded(write_kind::update, 9));
			stale.on_refused = [&refused_told] { ++refused_told; };
			write_unit fresh;
			fresh.label = "fresh";
			fresh.atomic = true;
			fresh.ops.push_back(guarded(write_kind::update, 1));
			fresh.ops.push_back(guarded(write_kind::remove, 1));
			fresh.on_refused = [&landed_told] { ++landed_told; };
			worker.enqueue(std::move(seed));
			worker.enqueue(std::move(stale));
			worker.enqueue(std::move(fresh));
			worker.pump();
			worker.stop_and_drain();
			const std::vector<std::string>& landed = fake.landed();
			check(refused_told == 1 && std::ranges::find(landed, std::string("g:5")) == landed.end(),
			      "persistence guarded write: an update matching no row refuses its atomic unit whole, insert included");
			check(landed_told == 0 && std::ranges::count(landed, std::string("g:1")) == 3,
			      "persistence guarded write: guarded statements that meet their row land (the same unit's earlier "
			      "statements counted)");
		}

		// MULTI-ROW WRITES (HB-0223): rows of table t by shape, each an id and a value it holds.
		static const row_shape shape_t{hb::shared::db::schema_kind::gamedata, "t", {"id", "held"}, {"id"}};
		static const row_shape shape_u{hb::shared::db::schema_kind::gamedata, "u", {"id", "held"}, {"id"}};
		const auto row_op = [](write_kind kind, std::int64_t key, std::int64_t held)
		{
			return shaped_row(kind, shape_t, {key, held});
		};
		// `count` shaped inserts into t keyed first, first + 1, ...
		const auto rows_of = [&row_op](std::string label, std::int64_t first, std::int64_t count, bool atomic)
		{
			write_unit unit;
			unit.label = std::move(label);
			unit.atomic = atomic;
			for (std::int64_t key = first; key < first + count; ++key)
			{
				unit.ops.push_back(row_op(write_kind::insert, key, 0));
			}
			return unit;
		};
		persistence_settings roomy_runs = fast;
		roomy_runs.max_ops_per_transaction = 10;

		// Which statements share a multi-row write: one kind and one shape, side by side; and a shape spelt out.
		{
			const std::vector<write_op> ops = {row_op(write_kind::insert, 1, 0),
			                                   row_op(write_kind::insert, 2, 0),
			                                   shaped_row(write_kind::insert, shape_u, {std::int64_t{3}, std::int64_t{0}}),
			                                   row_op(write_kind::overwrite, 5, 0),
			                                   row_op(write_kind::overwrite, 6, 0),
			                                   row_op(write_kind::overwrite, 7, 0)};
			const std::span<const write_op> all(ops);
			check(bulk_run_length(all) == 2 && bulk_run_length(all.subspan(2)) == 1 &&
			          bulk_run_length(all.subspan(3)) == 3 && bulk_run_length({}) == 0,
			      "persistence bulk: a run is statements of one kind and one shape, side by side");
			check(bulk_run_length(unit_of("n", 1, 3, false).ops) == 1,
			      "persistence bulk: statements given by name never share a multi-row write");
			const write_op named = unshaped(row_op(write_kind::overwrite, 5, 8));
			const hb::shared::db::fields named_values = {{"held", std::int64_t{8}}, {"id", std::int64_t{5}}};
			const hb::shared::db::where named_key = {{"id", std::int64_t{5}}};
			check(named.shape == nullptr && named.kind == write_kind::overwrite && named.table == "t" &&
			          named.values == named_values && named.condition == named_key,
			      "persistence bulk: a shaped statement spells out as its table, its values and its key");
			bool refused_width = false;
			try
			{
				static_cast<void>(shaped_row(write_kind::insert, shape_t, {std::int64_t{1}}));
			}
			catch (const std::invalid_argument&)
			{
				refused_width = true;
			}
			check(refused_width, "persistence bulk: a row that is not the shape's width is refused when it is made");
		}

		// Runs go whole, in order, inside the same transactions and budget; an overwrite replaces or adds its row.
		{
			auto backend = std::make_unique<scripted_persistence_backend>(script{});
			scripted_persistence_backend& fake = *backend;
			persistence_worker worker(std::move(backend), fast);
			check(worker.start(), "persistence bulk: the worker starts");
			write_unit saved;
			saved.label = "bulk";
			constexpr std::int64_t inserted_rows = 5;
			constexpr std::int64_t inserted_value = 1;
			constexpr std::int64_t overwritten_value = 9;
			for (std::int64_t key = 1; key <= inserted_rows; ++key)
			{
				saved.ops.push_back(row_op(write_kind::insert, key, inserted_value));
			}
			for (const std::int64_t key : {2, 6, 7, 3})
			{
				saved.ops.push_back(row_op(write_kind::overwrite, key, overwritten_value));
			}
			worker.enqueue(std::move(saved));
			worker.pump();
			worker.stop_and_drain();
			// Budget 3: inserts 1-3 | inserts 4-5 beside overwrite 2 (alone) | overwrites 6, 7, 3.
			check(fake.landed() == keys({1, 2, 3, 4, 5, 2, 6, 7, 3}) && fake.commits() == 3,
			      "persistence bulk: every statement lands once, in order, in the transactions the budget cuts");
			check(fake.runs() == 3 && fake.run_statements() == 8 && worker.stats().committed_ops == 9,
			      "persistence bulk: each run inside a transaction is one multi-row write, a lone statement its own");
			const std::optional<hb::shared::db::row_set> stored =
				fake.store().select(hb::shared::db::schema_kind::gamedata, "t", {"id", "held"}, {});
			std::map<std::int64_t, std::int64_t> held_by_id;
			if (stored.has_value())
			{
				for (const hb::shared::db::row_set::row_view row : *stored)
				{
					held_by_id.emplace(row.int64(0), row.int64(1));
				}
			}
			const std::map<std::int64_t, std::int64_t> expected = {
				{1, inserted_value},    {2, overwritten_value}, {3, overwritten_value}, {4, inserted_value},
				{5, inserted_value},    {6, overwritten_value}, {7, overwritten_value}};
			check(held_by_id == expected, "persistence bulk: an overwrite replaces the row its key holds, or adds it");
		}

		// A refused run is undone whole and retried a statement at a time: only the refused statement is lost.
		{
			auto backend = std::make_unique<scripted_persistence_backend>(
				script{{call::execute, 3, failure_kind::refused, 0}});
			const scripted_persistence_backend& fake = *backend;
			persistence_worker worker(std::move(backend), roomy_runs);
			check(worker.start(), "persistence bulk refusal: the worker starts");
			worker.enqueue(rows_of("q", 1, 4, false));
			worker.enqueue(rows_of("q2", 5, 2, false));
			worker.pump();
			worker.stop_and_drain();
			check(fake.landed() == keys({1, 2, 4, 5, 6}) && worker.stats().dropped_ops == 1 &&
			          worker.stats().committed_ops == 5 && fake.commits() == 1,
			      "persistence bulk refusal: a refused multi-row write costs only its refused statement");
			check(fake.runs() == 1 && fake.run_statements() == 2,
			      "persistence bulk refusal: the refused run went one at a time, the next run went whole");
		}

		// The same refusal inside an atomic unit still drops that whole unit and nothing else.
		{
			auto backend = std::make_unique<scripted_persistence_backend>(
				script{{call::execute, 4, failure_kind::refused, 0}});
			const scripted_persistence_backend& fake = *backend;
			persistence_worker worker(std::move(backend), roomy_runs);
			check(worker.start(), "persistence bulk atomic refusal: the worker starts");
			worker.enqueue(rows_of("x", 1, 2, false));
			worker.enqueue(rows_of("y", 3, 3, true));
			worker.enqueue(rows_of("z", 6, 2, false));
			worker.pump();
			worker.stop_and_drain();
			check(fake.landed() == keys({1, 2, 6, 7}) && worker.stats().dropped_ops == 3 && fake.commits() == 1,
			      "persistence bulk atomic refusal: the atomic unit is dropped whole, the runs around it land");
		}

		// A lock failure inside a run rolls the batch back and retries it whole.
		{
			auto backend = std::make_unique<scripted_persistence_backend>(
				script{{call::execute, 2, failure_kind::retryable, 0}});
			const scripted_persistence_backend& fake = *backend;
			persistence_worker worker(std::move(backend), roomy_runs);
			check(worker.start(), "persistence bulk retry: the worker starts");
			worker.enqueue(rows_of("l", 1, 3, false));
			worker.pump();
			worker.stop_and_drain();
			check(fake.landed() == keys({1, 2, 3}) && fake.commits() == 1 && fake.runs() == 1 &&
			          worker.stats().committed_ops == 3 && worker.stats().dropped_ops == 0,
			      "persistence bulk retry: a deadlocked multi-row write retries the batch whole, dropping nothing");
		}

		// A lost COMMIT replays the run as a run, and nothing lands twice.
		{
			auto backend = std::make_unique<scripted_persistence_backend>(
				script{{call::commit, 1, failure_kind::commit_unknown, 0}});
			const scripted_persistence_backend& fake = *backend;
			persistence_worker worker(std::move(backend), roomy_runs);
			check(worker.start(), "persistence bulk replay: the worker starts");
			worker.enqueue(rows_of("m", 1, 3, false));
			worker.pump();
			worker.stop_and_drain();
			check(fake.landed() == keys({1, 2, 3}) && fake.commits() == 1 && fake.replayed_executes() == 3 &&
			          fake.runs() == 2,
			      "persistence bulk replay: an unanswered COMMIT replays the multi-row write, and nothing lands twice");
		}

		// MySQL unreachable: new logins are refused, and a shutdown drops the queue instead of hanging.
		{
			persistence_settings patient = fast;
			patient.connection_retry = std::chrono::milliseconds{60000};
			script down;
			constexpr std::size_t failed_begins = 8;
			for (std::size_t nth = 1; nth <= failed_begins; ++nth)
			{
				down.push_back({call::begin, nth, failure_kind::connection_lost, 0});
			}
			auto backend = std::make_unique<scripted_persistence_backend>(down);
			const scripted_persistence_backend& fake = *backend;
			persistence_worker worker(std::move(backend), patient);
			check(worker.start(), "persistence outage: the worker starts");
			constexpr std::int64_t outage_character = 845;
			write_unit held = unit_of("o", 1, 2, false);
			held.characters = {outage_character};
			worker.enqueue(std::move(held));
			worker.pump();
			constexpr std::chrono::seconds report_wait{5};
			const auto give_up = std::chrono::steady_clock::now() + report_wait;
			while (!worker.stats().unreachable && std::chrono::steady_clock::now() < give_up)
			{
				std::this_thread::sleep_for(std::chrono::milliseconds{1});
				worker.pump();
			}
			check(worker.stats().unreachable && !worker.admits_new_logins(),
			      "persistence outage: a lost connection is reported and new logins are refused");
			// HB-0845: the outage's length grows while it lasts (the economy pause reads it)
			const double outage_then = worker.stats().unreachable_seconds;
			std::this_thread::sleep_for(std::chrono::milliseconds{2});
			worker.pump();
			check(worker.stats().unreachable_seconds > outage_then,
			      "persistence outage: the time out of reach is counted while it lasts");
			// HB-0845: a shutdown that drops a unit names it and its characters at ERROR
			struct drop_capture
			{
				std::mutex guard;
				std::vector<std::string> errors;
				static void on_line(void* context, log::level entry_level, std::string_view message)
				{
					auto* capture = static_cast<drop_capture*>(context);
					if (entry_level == log::level::error)
					{
						const std::scoped_lock lock(capture->guard);
						capture->errors.emplace_back(message);
					}
				}
			};
			drop_capture dropped_lines;
			log::set_observer(&drop_capture::on_line, &dropped_lines);
			const auto drain_started = std::chrono::steady_clock::now();
			worker.stop_and_drain();
			log::set_observer(nullptr, nullptr);
			const bool prompt = std::chrono::steady_clock::now() - drain_started < report_wait;
			check(prompt && fake.landed().empty() && worker.stats().dropped_ops == 2,
			      "persistence outage: the shutdown drain cuts the retry wait short and drops what cannot land");
			const bool named = std::ranges::any_of(dropped_lines.errors, [](const std::string& line)
			{
				return line.find("dropped unsaved 'o'") != std::string::npos &&
				       line.find(std::to_string(outage_character)) != std::string::npos;
			});
			check(named, "persistence outage (HB-0845): each unit dropped at shutdown is logged at ERROR with its "
			             "label and characters");
		}

		// HB-0845: a lost connection is never a refusal - the atomic unit is held, retried and lands; nobody is told
		{
			auto backend = std::make_unique<scripted_persistence_backend>(
				script{{call::execute, 1, failure_kind::connection_lost, 0}});
			const scripted_persistence_backend& fake = *backend;
			persistence_worker worker(std::move(backend), fast);
			check(worker.start(), "persistence lost connection: the worker starts");
			int refused_told = 0;
			write_unit held = unit_of("l", 1, 2, true);
			held.on_refused = [&refused_told] { ++refused_told; };
			worker.enqueue(std::move(held));
			worker.pump();
			worker.stop_and_drain();
			check(fake.landed() == keys({1, 2}) && refused_told == 0 && worker.stats().dropped_ops == 0,
			      "persistence lost connection (HB-0845): an atomic unit whose connection dropped is retried and lands "
			      "whole; its on_refused never runs");
		}

		// Back-pressure: past the soft limit the world refuses new logins, with no thread involved.
		{
			persistence_settings tight = fast;
			tight.soft_limit_ops = 2;
			persistence_worker worker(std::make_unique<scripted_persistence_backend>(script{}), tight);
			check(worker.admits_new_logins(), "persistence back-pressure: an empty queue admits logins");
			worker.enqueue(unit_of("s", 1, 3, false));
			worker.pump();
			check(!worker.admits_new_logins() && worker.stats().pending_ops == 3,
			      "persistence back-pressure: a queue past its soft limit refuses new logins");
		}

		// The shipped writer defaults (user decision 2026-09-29, db_off_tick sect. 7 "Loss window").
		{
			constexpr std::chrono::milliseconds decided_linger{20};
			constexpr std::size_t decided_cap = 100;
			const persistence_settings shipped{};
			check(shipped.flush_linger == decided_linger && shipped.anchor == linger_anchor::oldest_unit &&
			          shipped.max_ops_per_transaction == decided_cap &&
			          shipped.name == persistence_writer_name,
			      "persistence defaults: the writer lingers 20 ms from the oldest unit, up to 100 statements");
		}

		// The linger's anchor (db_off_tick sect. 7 "Loss window"), as a rule with no thread involved.
		{
			constexpr std::chrono::milliseconds linger{20};
			constexpr std::chrono::milliseconds waited{30};
			persistence_settings rule = fast;
			rule.flush_linger = linger;
			rule.anchor = linger_anchor::worker_wake;
			const auto now = std::chrono::steady_clock::now();
			check(linger_end(rule, now, now - waited) == now + linger,
			      "persistence linger: a worker_wake linger restarts at the wake, whatever the queue's age");
			rule.anchor = linger_anchor::oldest_unit;
			check(linger_end(rule, now, now - waited) == now - waited + linger,
			      "persistence linger: an oldest_unit linger ends a linger after the oldest unit's enqueue");
			check(linger_end(rule, now, now - waited) <= now,
			      "persistence linger: a unit older than the linger starts its batch at once");
			const auto round_trips = [](linger_anchor anchor)
			{
				return linger_anchor_from_name(linger_anchor_name(anchor)) == anchor;
			};
			check(round_trips(linger_anchor::oldest_unit) && round_trips(linger_anchor::worker_wake) &&
			          !linger_anchor_from_name("oldest").has_value(),
			      "persistence linger: the anchor names round-trip, and an unknown one is refused");
		}

		// The same rule on the thread: a unit the tick held before handing over lands a linger after its
		// ENQUEUE, not a linger after the worker woke. The margins are wide: 100 ms expected, 400 ms if restarted.
		{
			constexpr std::chrono::milliseconds long_linger{400};
			constexpr std::chrono::milliseconds held_by_tick{300};
			constexpr std::chrono::milliseconds landed_within{250};
			constexpr std::chrono::seconds give_up{5};
			constexpr std::size_t cap_never_reached = 1000;
			persistence_settings anchored = fast;
			anchored.flush_linger = long_linger;
			anchored.anchor = linger_anchor::oldest_unit;
			anchored.max_ops_per_transaction = cap_never_reached;
			persistence_worker worker(std::make_unique<scripted_persistence_backend>(script{}), anchored);
			check(worker.start(), "persistence anchored linger: the worker starts");
			worker.enqueue(unit_of("h", 1, 1, false));
			std::this_thread::sleep_for(held_by_tick);
			const auto handed = std::chrono::steady_clock::now();
			worker.pump();
			while (worker.stats().committed_ops == 0 && std::chrono::steady_clock::now() - handed < give_up)
			{
				std::this_thread::sleep_for(std::chrono::milliseconds{1});
				worker.pump();
			}
			const auto landed_after = std::chrono::steady_clock::now() - handed;
			check(worker.stats().committed_ops == 1 && landed_after < landed_within,
			      "persistence anchored linger: the linger counts from the enqueue, not from the worker's wake");
			worker.stop_and_drain();
		}

		// The statement cap still cuts an oldest_unit linger short.
		{
			constexpr std::chrono::milliseconds endless_linger{60000};
			constexpr std::chrono::seconds give_up{5};
			persistence_settings capped = fast;
			capped.flush_linger = endless_linger;
			capped.anchor = linger_anchor::oldest_unit;
			persistence_worker worker(std::make_unique<scripted_persistence_backend>(script{}), capped);
			check(worker.start(), "persistence capped linger: the worker starts");
			worker.enqueue(unit_of("k", 1, static_cast<std::int64_t>(capped.max_ops_per_transaction), false));
			const auto handed = std::chrono::steady_clock::now();
			worker.pump();
			while (worker.stats().committed_ops == 0 && std::chrono::steady_clock::now() - handed < give_up)
			{
				std::this_thread::sleep_for(std::chrono::milliseconds{1});
				worker.pump();
			}
			check(worker.stats().committed_ops == capped.max_ops_per_transaction,
			      "persistence capped linger: a full transaction commits without waiting out the linger");
			worker.stop_and_drain();
		}

		// A read at the head does not linger; a write behind it still lingers from its own enqueue.
		{
			constexpr std::chrono::milliseconds long_linger{400};
			constexpr std::chrono::milliseconds read_within{150};
			constexpr std::chrono::milliseconds write_not_before{300};
			constexpr std::chrono::seconds give_up{5};
			constexpr std::size_t cap_never_reached = 1000;
			persistence_settings lingering = fast;
			lingering.flush_linger = long_linger;
			lingering.anchor = linger_anchor::oldest_unit;
			lingering.max_ops_per_transaction = cap_never_reached;
			auto backend = std::make_unique<scripted_persistence_backend>(script{});
			const scripted_persistence_backend& fake = *backend;
			persistence_worker worker(std::move(backend), lingering);
			check(worker.start(), "persistence read at the head: the worker starts");
			bool read_ran = false;
			const auto handed = std::chrono::steady_clock::now();
			worker.enqueue(read_job{"head", [&read_ran](hb::shared::db::connection&)
			                        {
				                        return persistence_completion([&read_ran] { read_ran = true; });
			                        }});
			worker.enqueue(unit_of("w", 1, 1, false));
			worker.pump();
			while (!read_ran && std::chrono::steady_clock::now() - handed < give_up)
			{
				std::this_thread::sleep_for(std::chrono::milliseconds{1});
				worker.pump();
			}
			const auto read_after = std::chrono::steady_clock::now() - handed;
			check(read_ran && read_after < read_within,
			      "persistence read at the head: a read at the head of the queue runs without waiting out the linger");
			check(worker.stats().committed_ops == 0,
			      "persistence read at the head: the write queued behind it has not been pulled forward");
			while (worker.stats().committed_ops == 0 && std::chrono::steady_clock::now() - handed < give_up)
			{
				std::this_thread::sleep_for(std::chrono::milliseconds{1});
				worker.pump();
			}
			const auto write_after = std::chrono::steady_clock::now() - handed;
			check(fake.landed() == keys({1}) && write_after >= write_not_before,
			      "persistence read at the head: the write behind it still lingers from its own enqueue");
			worker.stop_and_drain();
		}

		return check.ok();
	}
#endif

} // namespace hb::server
