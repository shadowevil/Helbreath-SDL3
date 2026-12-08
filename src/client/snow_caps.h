#pragma once

#include "renderer.h"
#include "snow_look.h"
#include "worker_pool.h"

#include "shared/util/claude_testing.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <span>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace hb::client
{
	// HB-0905 phase 5: the snow caps painted per object art in the snow painter, drawn over the object at the map's snow
	// depth. The painter's art analysis (smoothed threshold, rim cover, face light, dusting relief, the height field's
	// slopes) is baked offline by src/tools/snow_painter/export_caps.py into general.hba: data/snow_caps.bin; the client
	// only thresholds those fields against the depth and composites (snow_layer.js capRender, overhangs, edgeStrip), one
	// texture per capped display id on a worker, re-made when the depth, light, tint or look steps.
	//
	// data/snow_caps.bin, little endian: "HBSC", u16 version, u16 count, then per cap: u16 display id, u16 art w, u16 art h,
	// i16 rect left, i16 rect top, u16 rect w, u16 rect h (the rect, in art px, may start cap_pad before the art), u8 bank
	// shade x255, u8 flags (0), u32 capped px; then rect-sized planes alpha (the art's) and threshold (0 uncapped, else the
	// depth x255 it gathers snow from), then per capped px in raster order: rim (x255), face light (x255), relief (int8),
	// slope x and y (int8), eave slope (int8).
	class snow_caps
	{
	public:
		static constexpr std::string_view data_entry = "data/snow_caps.bin";
		// caps re-composite in steps this big (a smaller depth change keeps the drawn texture)
		static constexpr double depth_step = 0.01;

		// What the caps composite under.
		struct params
		{
			double level = 0.0;   // the map's snow depth, 0..1 (0: no caps)
			double theta = 0.0;   // the light's direction, degrees, stepped (snow_field::theta_bake_step)
			bool sun = true;      // false: the moon's tint
			bool flat = false;    // the intensity's flat tier: hard caps, no relief, no lips
			snow_look look{};
		};

		// One drawable cap: its texture and where its top-left sits against the art's top-left.
		struct drawable
		{
			const texture* pixels = nullptr;
			int left = 0;
			int top = 0;
			int width = 0;
			int height = 0;
		};

#ifdef DEF_CLAUDE_TESTING
		struct frame_stats
		{
			std::size_t caps = 0;        // caps in the table
			std::size_t textures = 0;    // composited caps held
			std::size_t pending = 0;     // composites queued or running
			double compose_ms_last = 0.0; // the last composite, on its worker
		};
		[[nodiscard]] frame_stats stats() const;
#endif

		snow_caps() = default;
		~snow_caps();
		snow_caps(const snow_caps&) = delete;
		snow_caps& operator=(const snow_caps&) = delete;

		// Parses the table once (an empty or bad entry is logged and leaves no caps). The bytes are copied.
		void load(std::span<const std::uint8_t> bytes);
		[[nodiscard]] bool is_loaded() const { return m_loaded; }

		// The frame's params; a stepped change re-composites each cap the next time it is asked for.
		void set_params(const params& chosen);
		// Uploads finished composites and drops caps not drawn for a while; once per frame before the sprites.
		void prepare(renderer& target);
		// The cap of display id at the art size the client draws (a size the bake did not see draws no cap, logged once),
		// queueing its composite when stale. Its old texture draws until the new one lands.
		[[nodiscard]] drawable cap_of(std::uint16_t display_id, int art_width, int art_height);

	private:
		static constexpr std::uint16_t format_version = 1;
		static constexpr std::size_t uploads_per_frame = 2;
		static constexpr std::uint64_t evict_after_frames = 600; // a cap off view this long gives its texture back
		static constexpr double compose_report_ms = 50.0;        // a composite this slow is logged

		// the stepped params a composite takes: equal keys composite equal caps
		struct compose_key
		{
			int depth = 0;   // level / depth_step
			int theta = 0;   // degrees
			bool sun = true;
			bool flat = false;
			snow_look look{};
			[[nodiscard]] bool operator==(const compose_key&) const = default;
		};

		struct cap_entry
		{
			std::uint16_t display_id = 0;
			int art_width = 0;
			int art_height = 0;
			int left = 0;
			int top = 0;
			int width = 0;
			int height = 0;
			std::vector<std::uint8_t> alpha;     // width x height
			std::vector<std::uint8_t> threshold; // width x height, 0 = uncapped
			std::vector<std::uint8_t> rim;       // per capped px
			std::vector<std::uint8_t> face;
			std::vector<std::int8_t> relief;
			std::vector<std::int8_t> slope_x;
			std::vector<std::int8_t> slope_y;
			std::vector<std::int8_t> eave;
		};

		struct cap_state
		{
			std::unique_ptr<texture> pixels;
			compose_key drawn{};      // what pixels holds
			compose_key queued{};     // what the composite in flight makes
			bool has_pixels = false;
			bool in_flight = false;
			bool size_warned = false;
			std::uint64_t last_used = 0;
		};

		struct finished_compose
		{
			std::size_t index = 0;
			compose_key key{};
			std::vector<std::uint8_t> rgba;
			double milliseconds = 0.0;
		};

		// the composite of one cap under key (snow_layer.js capRender + overhangs), rgba width x height
		[[nodiscard]] static std::vector<std::uint8_t> compose(const cap_entry& cap, const compose_key& key);
		void queue(std::size_t index, const compose_key& key);

		std::vector<cap_entry> m_caps;                       // fixed once loaded: the workers read it
		std::unordered_map<std::uint16_t, std::size_t> m_by_id;
		std::vector<cap_state> m_states;                     // per m_caps entry, game thread only
		bool m_loaded = false;
		compose_key m_key{};
		bool m_live = false;
		std::uint64_t m_frame = 0;
#ifdef DEF_CLAUDE_TESTING
		double m_compose_ms_last = 0.0;
#endif

		std::mutex m_finished_mutex;
		std::vector<finished_compose> m_finished; // guarded by m_finished_mutex
		// made at the first composite; last: joined before anything a composite reads goes
		std::unique_ptr<worker_pool> m_workers;
	};
}
