#pragma once

#include "shared/util/claude_testing.h"

#ifdef DEF_CLAUDE_TESTING

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{

	// HB-0349 frame-time recorder: where each frame's wall time went, kept in a ring the bridge reads (the probe
	// reply's frame_times block) plus one perf.frame journal event per spike frame. A clock read per section
	// boundary and a few relaxed atomics; nothing allocates on the frame path.

	// The sections of one frame, in the order the loop runs them. The render_* rows split the in-world render.
	enum class frame_section : std::uint8_t
	{
		events,            // the event pump and the display-change check
		update,            // the fixed simulation steps
		network,           // the once-per-frame network pump
		render,            // the whole game render (every render_* row below is inside it)
		render_map,        // world layer bind and clear, ground tiles, debug ground overlays
		render_smoke,      // the HB-0348 teleport motes and the HB-0411 aim patch smoke: a rebuild when the set changed, then their draws
		render_items,      // splashes, light gathering, the depth-sorted draw list
		render_occluders,  // the HB-0341 occluder stamp
		render_bubble,     // the HB-0342 bubble prepare: the CPU alpha sampling of the body against nearer art
		render_depth,      // the depth stamp
		render_sprites,    // the depth-sorted sprite pass
		render_lights,     // the light layer, shadows, over-expose and visible sources
		render_strike_static, // the HB-0365 critical-strike static (inside the light block, split out of it)
		render_composite,  // the world layer composited onto the window
		render_overlays,   // names, damage numbers, item labels, say bubbles
		render_hud,        // chat, dialogs, the HUD bar, tooltips, the warp fade
		bridge,            // the agent bridge pump (a probe's GPU readback lands here)
		present,           // SDL_RenderPresent: submit plus the time blocked on the swapchain (vsync)
		pacing,            // the frame-cap or minimized sleep
		// not consumed time, measurements of the cap's pacer (both are inside or beside `pacing`, never work):
		pacing_late,       // how far past its deadline the cap's sleep woke
		pacing_lost,       // a frame that finished past its deadline: the grid time dropped by the resync
	};
	inline constexpr std::size_t frame_section_count = static_cast<std::size_t>(frame_section::pacing_lost) + 1;

	// What happened on a frame besides its timing: the first-use and burst work a spike is checked against.
	enum class frame_mark : std::uint8_t
	{
		sim_steps,          // fixed simulation steps run
		input_events,       // window events pumped
		art_rect_measures,  // HB-0340 first-sight art rects measured
		row_derivations,    // HB-0341 walk-behind column rows derived
		gpu_state_creates,  // custom shaders, samplers and render states created
		textures_created,   // textures created (uploads and render targets)
		texture_kib,        // kibibytes uploaded by those creations
		sharp_resamples,    // HB-0295 sharp UI frames resampled
		objects_appeared,   // object_appeared messages applied
		entities_appeared,  // entity_appeared messages applied
		log_lines,          // hb::log lines written (each one a flushed file write)
		journal_events,     // agent-journal events recorded
		pacing_resyncs,     // the cap's grid resynced to now: a frame finished past its deadline
		blend_additive,     // HB-0114 textured draws made with the additive blend
		blend_subtractive,  // ... the subtractive blend
		blend_lighten,      // ... the per-channel max (lighten) blend; no caller draws it today
		blend_screen,       // ... the screen blend (the lamp-pool merge)
	};
	inline constexpr std::size_t frame_mark_count = static_cast<std::size_t>(frame_mark::blend_screen) + 1;

	[[nodiscard]] std::string_view frame_section_name(frame_section section);
	[[nodiscard]] std::string_view frame_mark_name(frame_mark mark);

	class frame_timing
	{
	public:
		using clock = std::chrono::steady_clock;

		static frame_timing& get();

		frame_timing(const frame_timing&) = delete;
		frame_timing& operator=(const frame_timing&) = delete;

		// Closes the previous frame (its wall interval, its pending marks, a spike event) and opens this one. Called
		// first thing in the loop. `window_on` is the perf.frame channel's state: turning it on opens a new
		// measurement window, turning it off closes the current one.
		void begin_frame(std::uint64_t frame_number, std::uint64_t t_ms, bool window_on);

		// Adds `elapsed` to the open frame's section. Main thread only.
		void add(frame_section section, clock::duration elapsed);

		// Counts something that happened on the open frame. Safe from any thread.
		void note(frame_mark mark, std::uint32_t amount = 1)
		{
			m_pending_marks[static_cast<std::size_t>(mark)].fetch_add(amount, std::memory_order_relaxed);
		}

		// One RGBA8 texture created: counted, with the kibibytes its pixels take.
		void note_texture(int width, int height)
		{
			note(frame_mark::textures_created);
			note(frame_mark::texture_kib,
			     static_cast<std::uint32_t>(static_cast<std::int64_t>(width) * height * rgba_texel_bytes / bytes_per_kib));
		}

		// The probe block: p50 / p99 / max per section over the window, the over-budget counts and the worst frames.
		[[nodiscard]] std::string report_json() const;

	private:
		frame_timing();

		// one closed frame
		struct frame_record
		{
			std::uint64_t frame = 0;
			std::uint64_t t_ms = 0;          // the journal clock at the frame's start
			std::uint32_t interval_us = 0;   // start to the next frame's start: the frame's whole wall time
			std::array<std::uint32_t, frame_section_count> section_us{};
			std::array<std::uint32_t, frame_mark_count> marks{};

			// the wall time not spent blocked in present, asleep or in the bridge: the game's own work
			[[nodiscard]] std::uint32_t work_us() const;
		};

		// 32768 frames: about nine minutes at 60 Hz, longer than any measured route
		static constexpr std::size_t ring_capacity = 32768;
		// one 60 Hz period, the budget a frame paced by vsync or the 60 fps cap must fit
		static constexpr std::uint32_t budget_us = 16667;
		// one and a half periods: a frame this long certainly lost a whole frame, pacing jitter never reaches it
		static constexpr std::uint32_t missed_period_us = 25000;
		// a spike event is journaled past this: over the budget by more than pacing jitter
		static constexpr std::uint32_t spike_journal_us = 20000;
		// a frame whose bridge pump took this long, and whose own work fits the budget, is the tool's spike (a probe
		// readback, a screenshot): counted, then kept out of the figures
		static constexpr std::uint32_t bridge_heavy_us = 1000;
		// how many worst frames the report lists
		static constexpr std::size_t worst_frames = 12;
		// a section or mark below this is left out of a worst-frame or spike breakdown, to keep it readable
		static constexpr std::uint32_t breakdown_min_us = 100;
		// the two percentiles reported
		static constexpr double median_fraction = 0.50;
		static constexpr double tail_fraction = 0.99;
		static constexpr double microseconds_per_millisecond = 1000.0;
		static constexpr double microseconds_per_second = 1000000.0;
		// an RGBA8 texel, and a kibibyte, for note_texture
		static constexpr std::int64_t rgba_texel_bytes = 4;
		static constexpr std::int64_t bytes_per_kib = 1024;

		// The closed frame as a perf.frame / frame_spike journal event.
		void journal_spike(const frame_record& record) const;
		// Records in the window, oldest first, by index into the ring.
		void window_indices(std::vector<std::size_t>& out) const;

		std::vector<frame_record> m_ring;   // sized once to ring_capacity
		std::size_t m_next = 0;             // the slot the next closed frame goes into
		std::size_t m_count = 0;            // closed frames held (<= ring_capacity)
		frame_record m_open;                // the frame being measured
		clock::time_point m_open_started{};
		bool m_has_open = false;
		std::uint64_t m_journal_seq_at_open = 0;

		// the measurement window: frames numbered [m_window_first, m_window_end) - end 0 while open
		std::uint64_t m_window_first = 0;
		std::uint64_t m_window_end = 0;
		bool m_window_on = true;

		std::array<std::atomic<std::uint32_t>, frame_mark_count> m_pending_marks{};
	};

	// Splits one run of code into consecutive sections: each split charges the time since the previous one.
	class frame_lap
	{
	public:
		frame_lap()
			: m_last(frame_timing::clock::now())
		{
		}

		void split(frame_section section)
		{
			const frame_timing::clock::time_point now = frame_timing::clock::now();
			frame_timing::get().add(section, now - m_last);
			m_last = now;
		}

	private:
		frame_timing::clock::time_point m_last;
	};

} // namespace hb::client

#endif // DEF_CLAUDE_TESTING
