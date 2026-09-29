#pragma once

#include "shared/db/connection.h"
#include "shared/db/database.h"
#include "shared/db/schemas.h"

#include <chrono>
#include <cstddef>
#include <functional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace hb::server
{

	// WHAT THE TICK HANDS THE PERSISTENCE WORKER (.claude/design/plans/db_off_tick.md sect. 4). Everything
	// here is a VALUE copied at enqueue time: the worker never reads tick memory (risk R5).

	enum class write_kind
	{
		insert,
		update,
		remove,
	};

	// One facade statement. Idempotent by construction (sect. 4.6): an insert carries its own key, an update
	// writes absolute values, a remove is by key - so a batch whose COMMIT went unanswered replays safely.
	struct write_op
	{
		write_kind kind = write_kind::update;
		hb::shared::db::schema_kind schema = hb::shared::db::schema_kind::gamedata;
		std::string table;
		// The inserted or updated columns; empty for a remove.
		hb::shared::db::fields values;
		// The update / remove condition. For an insert, the row's key: a replay that finds it landed skips it.
		hb::shared::db::where condition;
	};

	// One or more statements the tick enqueues together. An ATOMIC unit lands whole in one transaction or not
	// at all; any other unit may be split across transactions at a statement boundary.
	struct write_unit
	{
		std::string label;
		std::vector<write_op> ops;
		bool atomic = false;
		// Log one line when the unit has landed (the boot population, a world save) - not the routine ones.
		bool report = false;
	};

	// Applied on the tick thread once per loop pass. May touch tick state; it was built on the worker from
	// values only.
	using persistence_completion = std::function<void()>;

	// A read run on the worker's connection, in queue order (so it sees every write enqueued before it). It
	// captures values only, never tick state, and returns what the tick applies - or an empty function.
	using read_work = std::function<persistence_completion(hb::shared::db::connection&)>;

	struct read_job
	{
		std::string label;
		read_work work;
	};

	// One entry of the ordered queue, stamped when the tick handed it over (the back-pressure age).
	struct queued_item
	{
		std::variant<write_unit, read_job> body;
		std::chrono::steady_clock::time_point enqueued_at{};
	};

	// Statements an item costs the queue (a read job counts as none).
	[[nodiscard]] std::size_t op_count(const queued_item& item);

	// A unit of one statement - the shape of every per-event write (a reap, a despawn, a respawn).
	[[nodiscard]] write_unit single_statement_unit(std::string_view label, write_op op);

} // namespace hb::server
