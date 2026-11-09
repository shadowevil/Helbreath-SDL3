#pragma once

#include "renderer.h" // rect
#include "ui_text_memo.h" // face_stamp - the lock glyph's measured width

#include <cstddef>
#include <span>
#include <string>
#include <vector>

namespace hb::client
{

	struct screen_context;
	class font;

	// HB-0896: the kit's stage cells - the capacity of an upgradable container as a strip of cells (the warehouse's
	// storage; a bag size or a guild vault would use them too). One cell for the base and one per bought-in stage,
	// each showing its size ("50", "+25"): a bought cell is filled, an unbought one carries the kit lock glyph, and the
	// next stage to buy has a gold rim. A stage bought just now plays the Burst: the cell flashes and pops with rings,
	// "+N" floats up and fades, the owned count ticks up, then the gold rim moves on to the next cell.
	class stage_cells
	{
	public:
		static constexpr int cell_height = 18;
		static constexpr int cell_gap = 3;
		static constexpr int cells_per_row_max = 9; // past this the strip wraps onto another row

		// The slots each cell adds ([0] = the base, then one per stage) and the highest bought stage (0 = base only).
		// A running Burst keeps playing across a re-set.
		void set_stages(std::span<const int> slots, int bought_stage);
		// Plays the Burst on `stage` (1..N), the cell just bought; set_stages has already carried the new bought stage.
		void start_burst(int stage);
		void update(double step_seconds);

		// The owned capacity the strip shows now: the bought total, ticking up to the new one while a Burst runs.
		[[nodiscard]] int owned_shown() const;
		// True while the owned count should read lit (the Burst's count tick and its hold).
		[[nodiscard]] bool count_lit() const;

		// The strip's height for `cell_count` cells (wrapped past cells_per_row_max).
		[[nodiscard]] static int height(std::size_t cell_count);
		// Draws the strip across `area` (its width; the strip starts at area.y).
		void draw(renderer& target, screen_context& ctx, const rect& area) const;

	private:
		static constexpr double burst_seconds = 1.8; // the mockup's 54 frames at 33 ms
		// the Burst's timeline in fractions of burst_seconds
		static constexpr double flash_in_start = 0.15;
		static constexpr double flash_in_end = 0.3;
		static constexpr double flash_out_end = 0.75;
		static constexpr double pop_end = 0.55;
		static constexpr double fill_in_end = 0.4;
		static constexpr double tick_start = 0.45;
		static constexpr double tick_end = 0.85;
		static constexpr double settle_start = 0.7;
		static constexpr double settle_end = 0.9;
		static constexpr double rim_move_start = 0.8;
		static constexpr double rim_move_end = 0.95;
		static constexpr double float_start = 0.3;
		static constexpr double float_end = 0.9;
		static constexpr double count_lit_end = 0.95;
		static constexpr double pop_growth = 0.18;     // the cell grows by this much at the pop's peak
		static constexpr int ring_count = 3;
		static constexpr int ring_step = 3;            // px each ring grows beyond the last
		static constexpr int flash_alpha_max = 200;
		static constexpr int ring_alpha_max = 140;
		static constexpr int float_rise = 10;          // px the "+N" climbs above the cell
		static constexpr int lock_text_gap = 3;        // between the lock glyph and the size

		// one cell's place in the strip
		[[nodiscard]] rect cell_rect(const rect& area, std::size_t index) const;
		[[nodiscard]] double burst_progress() const { return m_burst_seconds / burst_seconds; }
		[[nodiscard]] static std::string size_text(std::size_t index, int slots);

		void draw_cell(renderer& target, screen_context& ctx, const rect& cell, std::size_t index, bool owned,
		               bool next, double rim_mix) const;
		// the burst cell grown by the pop, computed once per draw and handed to both burst draws
		[[nodiscard]] rect popped_rect(const rect& cell) const;
		[[nodiscard]] int lock_width(font& icons) const; // measured once per face bake
		void draw_burst_cell(renderer& target, const rect& popped) const;
		void draw_burst_effects(renderer& target, screen_context& ctx, const rect& cell, const rect& popped,
		                        std::size_t index) const;

		std::vector<int> m_slots;
		int m_bought = 0;
		int m_burst_stage = 0; // the cell playing its Burst (0 = none)
		double m_burst_seconds = 0.0;
		mutable int m_lock_width = 0;
		mutable face_stamp m_lock_stamp;
	};

} // namespace hb::client
