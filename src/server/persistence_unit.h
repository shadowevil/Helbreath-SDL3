#pragma once

#include "shared/db/connection.h"
#include "shared/db/database.h"
#include "shared/db/schemas.h"

#include <chrono>
#include <cstddef>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace hb::server
{

	// WHAT THE TICK HANDS THE PERSISTENCE WORKER (.claude/design/plans/completed/db_off_tick.md sect. 4). Everything
	// here is a VALUE copied at enqueue time: the worker never reads tick memory (risk R5).

	enum class write_kind
	{
		insert,
		update,
		remove,
		// The row's whole state, key included: an upsert on its shape's key, which also puts a missing row back.
		// A run of its shape lands as one multi-row statement, a lone one as a run one row long.
		overwrite,
	};

	// A TABLE'S ROWS AS THE TICK WRITES THEM WHOLE (HB-0223), named once: a statement of this shape carries only
	// its values, and side by side such statements go to the database as one multi-row write. Lives as a static.
	struct row_shape
	{
		hb::shared::db::schema_kind schema = hb::shared::db::schema_kind::gamedata;
		std::string table;
		// Every column of a row, in the order a statement's values come.
		std::vector<std::string> columns;
		// The columns among them that are the row's key: a primary key or one unique index.
		std::vector<std::string> key_columns;
	};

	// One facade statement. Idempotent by construction (sect. 4.6): an insert carries its own key, an update or
	// an overwrite writes absolute values, a remove is by key - so a batch whose COMMIT went unanswered replays safely.
	struct write_op
	{
		write_kind kind = write_kind::update;
		hb::shared::db::schema_kind schema = hb::shared::db::schema_kind::gamedata;
		std::string table;
		// The inserted, updated or overwritten columns; empty for a remove.
		hb::shared::db::fields values;
		// The update / remove condition. For an insert, the row's key: a replay that finds it landed skips it.
		// For an overwrite, the row's key, which its values hold too.
		hb::shared::db::where condition;
		// A SHAPED insert or overwrite (shaped_row): the row's values in shape->columns order, with schema,
		// table, values and condition left to the shape (unshaped() spells them out).
		const row_shape* shape = nullptr;
		hb::shared::db::value_row row;
		// An update or remove that must match a row, or the database refuses it (and an atomic unit with it): a
		// guarded write meeting no row is stale (HB-0605). Not asked of a replay, which may meet its own landed work.
		bool must_match = false;
		// An update only (HB-0840 F.10): the condition AND this column set AND outside its list.
		std::optional<hb::shared::db::not_one_of> excluded;
	};

	// An update or remove by its condition (an update's exclusion included) on `view`: rows matched, or -1. An
	// exclusion update that matched rows logs the count.
	[[nodiscard]] std::int64_t execute_conditioned(hb::shared::db::database& view, const write_op& op);

	// One row of `shape` as a statement; std::invalid_argument when the value count is not the shape's width or
	// the kind is neither insert nor overwrite.
	[[nodiscard]] write_op shaped_row(write_kind kind, const row_shape& shape, hb::shared::db::value_row row);

	// A shaped statement spelt out by name - its table, its values and its key as the condition - for the paths
	// that run or describe it alone. Any other statement comes back as it is.
	[[nodiscard]] write_op unshaped(const write_op& op);

	// The fewest statements worth one multi-row write.
	inline constexpr std::size_t min_bulk_run = 2;

	// How many statements at the front of `ops` may go to the database as ONE multi-row write: statements of one
	// kind and one shape. 1 when the first is not shaped or shares with nothing.
	[[nodiscard]] std::size_t bulk_run_length(std::span<const write_op> ops);

	// Applied on the tick thread once per loop pass. May touch tick state; it was built on the worker from
	// values only.
	using persistence_completion = std::function<void()>;

	// HB-0887: one stack_balances change a unit carries, so a refusal can take it back out of the tick's mirror.
	struct ledger_delta
	{
		std::int64_t holder_kind = 0;
		std::int64_t holder_id = 0;
		std::int64_t item_id = 0;
		std::int64_t delta = 0;
		// HB-0891: a reused id's burn records the row's write time before it (nullopt = an opening row), so a refusal
		// puts the row back with that time, never with now.
		bool stamp_kept = false;
		std::optional<std::int64_t> stamp_before;
		// HB-0891: a settle adopting a kept-time key; its token, cleared by a refusal (0 = none).
		std::uint64_t stamp_settle = 0;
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
		// Applied on the tick when the database REFUSED this atomic unit and it was dropped whole (HB-0259), so
		// its owner can stop counting it as written. Never for a retried failure or a shutdown drop.
		persistence_completion on_refused;
		// HB-0887: the ledger postings in `ops`; on a refusal the worker's ledger hook reverts them before on_refused.
		std::vector<ledger_delta> ledger;
		// HB-0845: the characters whose rows it writes (as enqueued), named when a shutdown drops it unsaved.
		std::vector<std::int64_t> characters;
		// HB-0845: it adds to a bag and a refusal takes that back, so no item of its characters may leave until it has
		// landed or been put back (the world holds them behind it; items_may_leave).
		bool holds_items = false;
	};

	// HB-0887: the tick's handler for a refused unit's ledger postings.
	using ledger_refusal = std::function<void(const std::vector<ledger_delta>&)>;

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
